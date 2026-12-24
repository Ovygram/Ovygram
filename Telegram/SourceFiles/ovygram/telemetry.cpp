#include "ovygram/telemetry.h"

#include "ovygram/auto_update.h"
#include "ovygram/i18n.h"
#include "ovygram/telemetry_crash_marker.h"
#include "settings.h"

#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QElapsedTimer>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QLockFile>
#include <QtCore/QSaveFile>
#include <QtCore/QTimer>
#include <QtCore/QUuid>

#include <algorithm>

namespace Ovygram::Telemetry {
namespace {

constexpr auto kEndpoint = "https://api.ovygram.opik.net/v1/telemetry/events";
constexpr auto kBatchSize = 32;
constexpr auto kMaxQueued = 256;
constexpr auto kMaxEventAgeDays = 30;
constexpr auto kFirstRetryMs = 30'000;
constexpr auto kMaxRetryMs = 60 * 60 * 1000;
constexpr auto kStartupCrashWindowMs = 15'000;
constexpr auto kConsecutiveCrashThreshold = 4;

QString NewId() {
	return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

QString Directory() {
	return cWorkingDir() + u"tdata/"_q;
}

QString FilePath() {
	return Directory() + u"ovygram_diagnostics.json"_q;
}

QString CrashMarkerPath() {
	return Directory() + u"ovygram_fatal_exit"_q;
}

QString PluginsDirectory() {
	return cWorkingDir() + u"plugins/"_q;
}

QString StartupWindowPath() {
	return PluginsDirectory() + u"startup_window"_q;
}

QString StartupCrashPath() {
	return PluginsDirectory() + u"startup_crash"_q;
}

QString CrashStreakPath() {
	return PluginsDirectory() + u"crash_streak"_q;
}

int ReadCrashStreak() {
	auto file = QFile(CrashStreakPath());
	if (!file.open(QIODevice::ReadOnly)) {
		return 0;
	}
	auto ok = false;
	const auto value = QString::fromUtf8(file.read(32)).trimmed().toInt(&ok);
	return (ok && value > 0) ? value : 0;
}

void WriteCrashStreak(int value) {
	QDir().mkpath(PluginsDirectory());
	auto file = QFile(CrashStreakPath());
	if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		file.write(QByteArray::number(std::max(0, value)));
	}
}

struct ReadResult {
	enum class Status {
		Missing,
		Ok,
		Invalid,
	};
	Status status = Status::Missing;
	QJsonObject object;
};

ReadResult Read() {
	const auto path = FilePath();
	if (!QFileInfo::exists(path)) {
		return { ReadResult::Status::Missing, {} };
	}
	auto file = QFile(path);
	if (!file.open(QIODevice::ReadOnly)) {
		return { ReadResult::Status::Invalid, {} };
	}
	auto parseError = QJsonParseError();
	const auto doc = QJsonDocument::fromJson(file.read(128 * 1024), &parseError);
	if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
		return { ReadResult::Status::Invalid, {} };
	}
	return { ReadResult::Status::Ok, doc.object() };
}

bool EnabledFromRead(const ReadResult &read) {
	if (read.status == ReadResult::Status::Missing) {
		return true;
	}
	if (read.status != ReadResult::Status::Ok) {
		return false;
	}
	const auto value = read.object.value(u"enabled"_q);
	return value.isBool() ? value.toBool() : false;
}

QJsonObject Event(const QString &kind) {
	const auto version = AutoUpdate::Instance().installedVersion();
	return {
		{ u"id"_q, NewId() },
		{ u"occurred_at"_q, QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs) },
		{ u"kind"_q, kind },
		{ u"platform"_q, CurrentUpdatePlatformKey() },
		{ u"version"_q, version.ovygramVersion },
		{ u"build"_q, std::max(0, version.build) },
		{ u"channel"_q, UpdateChannelName(AutoUpdate::Instance().channel()) },
	};
}

class Profile final {
public:
	void start(bool confirmedPreviousCrash) {
		if (_lock || cTestAgent()) {
			return;
		}
		QDir().mkpath(Directory());
		auto lock = std::make_unique<QLockFile>(FilePath() + u".lock"_q);
		lock->setStaleLockTime(0);
		if (!lock->tryLock(0)) {
			return;
		}
		_lock = std::move(lock);
		const auto read = Read();
		_enabled = EnabledFromRead(read);
		auto data = (read.status == ReadResult::Status::Ok) ? read.object : QJsonObject();
		_id = data.value(u"installation_id"_q).toString();
		if (QUuid(_id).version() != QUuid::Random) {
			_id = NewId();
			data.remove(u"queue"_q);
			data.remove(u"previous_exit"_q);
		}
		_token = data.value(u"installation_token"_q).toString();
		if (QUuid(_token).version() != QUuid::Random) {
			_token = NewId();
		}
		const auto fatalExit = QFileInfo(CrashMarkerPath()).size() > 0;
		const auto realCrash = confirmedPreviousCrash || fatalExit;
		const auto hadStartupWindow = QFileInfo::exists(StartupWindowPath());
		QFile::remove(StartupWindowPath());
		auto crashStreak = 0;
		if (realCrash) {
			crashStreak = ReadCrashStreak() + 1;
			WriteCrashStreak(crashStreak);
		} else {
			QFile::remove(CrashStreakPath());
		}
		if (realCrash
			&& (hadStartupWindow || crashStreak >= kConsecutiveCrashThreshold)) {
			QDir().mkpath(PluginsDirectory());
			auto marker = QFile(StartupCrashPath());
			if (marker.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
				marker.write(hadStartupWindow
					? "startup_crash"
					: "consecutive_crashes");
			}
		}
		armStartupCrashGuard();
		if (_enabled) {
			_queue = data.value(u"queue"_q).toArray();
			auto previous = data.value(u"previous_exit"_q).toObject();
			if (!previous.isEmpty()) {
				previous.insert(u"kind"_q, realCrash ? u"client_crash"_q : u"unclean_exit"_q);
				previous.insert(u"occurred_at"_q, QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
				append(previous);
			}
			beginSession();
		}
		if (read.status != ReadResult::Status::Invalid) {
			persist();
		}
	}

	void finish() {
		if (!_lock) {
			return;
		}
		stopTransport();
		clearStartupWindow();
		disarmCrashMarker();
		_previousExit = QJsonObject();
		persist();
		_lock.reset();
	}

	void windowOpened() {
		if (!_lock) {
			return;
		}
		_windowOpened = true;
		if (!_lastOpen.isValid() || _lastOpen.elapsed() >= 1000) {
			_lastOpen.start();
			record(u"window_opened"_q);
		}
	}

	void hostStarted() {
		_hostRunning = true;
		record(u"plugin_host_started"_q);
	}

	void hostFailed() {
		if (_hostRunning) {
			_hostRunning = false;
			record(u"plugin_host_failed"_q);
		}
	}

	bool enabled() const {
		return _lock ? _enabled : EnabledFromRead(Read());
	}

	QString id() const {
		if (_lock) {
			return _id;
		}
		const auto read = Read();
		return (read.status == ReadResult::Status::Ok)
			? read.object.value(u"installation_id"_q).toString()
			: QString();
	}

	bool setEnabled(bool enabled) {
		if (!_lock) {
			return false;
		}
		if (_enabled == enabled) {
			return persist();
		}
		const auto previousEnabled = _enabled;
		const auto previousQueue = _queue;
		const auto previousExit = _previousExit;
		_enabled = enabled;
		if (_enabled) {
			beginSession();
			if (_hostRunning) {
				append(Event(u"plugin_host_started"_q));
			}
			if (_windowOpened) {
				append(Event(u"window_opened"_q));
			}
			if (!persist()) {
				stopTransport();
				_enabled = previousEnabled;
				_queue = previousQueue;
				_previousExit = previousExit;
				return false;
			}
			schedule();
			return true;
		}
		stopTransport();
		_queue = QJsonArray();
		_previousExit = QJsonObject();
		return persist();
	}

private:
	void armStartupCrashGuard() {
		QDir().mkpath(PluginsDirectory());
		auto windowFile = QFile(StartupWindowPath());
		if (windowFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
			windowFile.write(QByteArray::number(QDateTime::currentSecsSinceEpoch()));
		}
		CrashMarker::Arm(CrashMarkerPath());
		_startupWindowTimer = std::make_unique<QTimer>();
		_startupWindowTimer->setSingleShot(true);
		QObject::connect(_startupWindowTimer.get(), &QTimer::timeout, [] {
			QFile::remove(StartupWindowPath());
		});
		_startupWindowTimer->start(kStartupCrashWindowMs);
	}

	void clearStartupWindow() {
		if (_startupWindowTimer) {
			_startupWindowTimer->stop();
			_startupWindowTimer.reset();
		}
		QFile::remove(StartupWindowPath());
	}

	void beginSession() {
		_previousExit = Event(u"unclean_exit"_q);
		append(Event(u"app_started"_q));
	}

	void disarmCrashMarker() {
		CrashMarker::Disarm();
		QFile::remove(CrashMarkerPath());
	}

	void append(const QJsonObject &event) {
		_queue.append(event);
		while (_queue.size() > kMaxQueued) {
			_queue.removeFirst();
		}
	}

	void record(const QString &kind) {
		if (!_lock || !_enabled) {
			return;
		}
		append(Event(kind));
		persist();
		schedule();
	}

	bool persist() const {
		auto file = QSaveFile(FilePath());
		if (!file.open(QIODevice::WriteOnly)) {
			return false;
		}
		file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
		const auto data = QJsonDocument(QJsonObject{
			{ u"installation_id"_q, _id },
			{ u"installation_token"_q, _token },
			{ u"enabled"_q, _enabled },
			{ u"queue"_q, _queue },
			{ u"previous_exit"_q, _previousExit },
		}).toJson(QJsonDocument::Compact);
		return (file.write(data) == data.size()) && file.commit();
	}

	void stopTransport() {
		_timer.reset();
		if (_reply) {
			QObject::disconnect(_reply, nullptr, _network.get(), nullptr);
			_reply->abort();
			_reply = nullptr;
		}
		_network.reset();
		_retryMs = kFirstRetryMs;
	}

	void schedule(int delay = 250) {
		if (!_enabled || !_windowOpened || _queue.isEmpty() || _reply) {
			return;
		}
		if (!_timer) {
			_timer = std::make_unique<QTimer>();
			_timer->setSingleShot(true);
			QObject::connect(_timer.get(), &QTimer::timeout, [this] { send(); });
		}
		if (!_timer->isActive()) {
			_timer->start(delay);
		}
	}

	void send() {
		const auto cutoff = QDateTime::currentDateTimeUtc().addDays(-kMaxEventAgeDays);
		auto batch = QJsonArray();
		auto valid = QJsonArray();
		for (const auto &entry : _queue) {
			const auto event = entry.toObject();
			if (QDateTime::fromString(event.value(u"occurred_at"_q).toString(), Qt::ISODateWithMs) >= cutoff) {
				valid.append(event);
				if (batch.size() < kBatchSize) {
					batch.append(event);
				}
			}
		}
		_queue = std::move(valid);
		if (batch.isEmpty()) {
			persist();
			return;
		}
		if (!_network) {
			_network = std::make_unique<QNetworkAccessManager>();
		}
		auto request = QNetworkRequest(QUrl(QString::fromLatin1(kEndpoint)));
		request.setHeader(QNetworkRequest::ContentTypeHeader, u"application/json"_q);
		request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
		request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
		request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
		request.setTransferTimeout(10'000);
		const auto data = QJsonDocument(QJsonObject{
			{ u"installation_id"_q, _id },
			{ u"installation_token"_q, _token },
			{ u"events"_q, batch },
		}).toJson(QJsonDocument::Compact);
		const auto reply = _network->post(request, data);
		_reply = reply;
		QObject::connect(reply, &QNetworkReply::finished, _network.get(), [=, this] {
			const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
			_reply = nullptr;
			reply->deleteLater();
			if (status == 204 || status == 400 || status == 422) {
				auto remaining = QJsonArray();
				for (const auto &entry : _queue) {
					if (!batch.contains(entry)) {
						remaining.append(entry);
					}
				}
				_queue = std::move(remaining);
				persist();
				_retryMs = kFirstRetryMs;
				schedule();
			} else {
				schedule(_retryMs);
				_retryMs = std::min(_retryMs * 2, kMaxRetryMs);
			}
		});
	}

	std::unique_ptr<QLockFile> _lock;
	QString _id;
	QString _token;
	QJsonArray _queue;
	QJsonObject _previousExit;
	bool _enabled = true;
	bool _windowOpened = false;
	bool _hostRunning = false;
	QElapsedTimer _lastOpen;
	std::unique_ptr<QTimer> _timer;
	std::unique_ptr<QTimer> _startupWindowTimer;
	std::unique_ptr<QNetworkAccessManager> _network;
	QPointer<QNetworkReply> _reply;
	int _retryMs = kFirstRetryMs;
};

Profile &Instance() {
	static auto result = Profile();
	return result;
}

} // namespace

void Start(bool confirmedPreviousCrash) { Instance().start(confirmedPreviousCrash); }
void Finish() { Instance().finish(); }
void WindowOpened() { Instance().windowOpened(); }
void PluginHostStarted() { Instance().hostStarted(); }
void PluginHostFailed() { Instance().hostFailed(); }
bool Enabled() { return Instance().enabled(); }
bool SetEnabled(bool enabled) { return Instance().setEnabled(enabled); }
QString InstallationId() { return Instance().id(); }

QString SupportDetails() {
	const auto version = AutoUpdate::Instance().installedVersion();
	const auto channel = UpdateChannelName(AutoUpdate::Instance().channel());
	return Tr(
		u"Installation ID: %1\nOvygram: %2 (build %3)\nPlatform: %4\nUpdate channel: %5"_q,
		u"ID установки: %1\nOvygram: %2 (сборка %3)\nПлатформа: %4\nКанал обновлений: %5"_q
	).arg(InstallationId(), version.ovygramVersion, QString::number(version.build), CurrentUpdatePlatformKey(), channel);
}

} // namespace Ovygram::Telemetry
