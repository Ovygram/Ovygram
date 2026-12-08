#include "ovygram/plugin_media.h"

#include "base/weak_ptr.h"
#include "core/application.h"
#include "core/file_utilities.h"
#include "data/data_document.h"
#include "data/data_photo.h"
#include "data/data_download_manager.h"
#include "data/data_session.h"
#include "data/stickers/data_stickers.h"
#include "history/history.h"
#include "history/history_item.h"
#include "main/main_session.h"
#include "media/audio/media_audio.h"
#include "media/audio/media_audio_track.h"
#include "media/media_video_frames.h"
#include "ui/chat/attach/attach_prepare.h"
#include "media/player/media_player_instance.h"
#include "ovygram/i18n.h"
#include "ovygram/plugin_install.h"
#include "ovygram/protected_ui.h"

#include <QtCore/QBuffer>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QPointer>
#include <QtCore/QUuid>
#include <QtCore/QTimer>
#include <QtGui/QImage>
#include <QtWidgets/QWidget>
#include <algorithm>
#include <stdexcept>

namespace Ovygram {
namespace {
bool PickerOpen = false;
constexpr auto kReadSize = 256 * 1024;
constexpr auto kLocalMediaLimit = 12 * 1024 * 1024;
constexpr auto kLocalAudioDuration = 120 * 1000;

QJsonObject CachedDocument(not_null<DocumentData*> document) {
	const auto sticker = document->sticker();
	return {
		{ u"id"_q, QString::number(document->id) },
		{ u"size"_q, qint64(document->size) },
		{ u"mime_type"_q, document->mimeString() },
		{ u"emoji"_q, sticker ? sticker->alt : QString() },
	};
}

QJsonValue StickerCache(Main::Session &session, const QString &kind, uint64 setId) {
	auto &stickers = session.data().stickers();
	const auto &sets = stickers.sets();
	auto result = QJsonArray();
	if (kind == u"set"_q) {
		const auto i = sets.find(setId);
		if (i != end(sets)) {
			for (const auto document : i->second->stickers) result.push_back(CachedDocument(document));
		}
	} else if (kind == u"sets"_q) {
		for (const auto id : stickers.setsOrder()) {
			const auto i = sets.find(id);
			if (i == end(sets)) continue;
			const auto &set = *i->second;
			result.push_back(QJsonObject{
				{ u"id"_q, QString::number(id) }, { u"title"_q, set.title },
				{ u"short_name"_q, set.shortName }, { u"count"_q, set.count },
			});
		}
	} else if (kind == u"gifs"_q) {
		for (const auto document : stickers.savedGifs()) result.push_back(CachedDocument(document));
	} else if (kind == u"recent"_q || kind == u"favorites"_q) {
		const auto i = sets.find(kind == u"recent"_q
			? Data::Stickers::CloudRecentSetId : Data::Stickers::FavedSetId);
		if (i != end(sets)) {
			for (const auto document : i->second->stickers) result.push_back(CachedDocument(document));
		} else if (kind == u"recent"_q) {
			for (const auto &[document, index] : stickers.getRecentPack()) {
				result.push_back(CachedDocument(document));
			}
		}
	}
	return result;
}

QJsonObject Probe(const QByteArray &data) {
	const auto video = Media::Video::ReadFileInfo(QString(), data);
	if (video.valid()) {
		return { { u"kind"_q, u"video"_q },
			{ u"duration_ms"_q, qint64(video.duration) },
			{ u"width"_q, video.dimensions.width() }, { u"height"_q, video.dimensions.height() } };
	}
	const auto audio = Media::Player::PrepareForSending(QString(), data);
	if (const auto song = std::get_if<Ui::PreparedFileInformation::Song>(&audio.media)) {
		return { { u"kind"_q, u"audio"_q },
			{ u"duration_ms"_q, qint64(song->duration) },
			{ u"title"_q, song->title }, { u"performer"_q, song->performer } };
	}
	return {};
}

QJsonValue Playback(not_null<Main::Session*> session, const QJsonObject &command) {
	const auto kind = command.value(u"kind"_q).toString();
	if (kind != u"song"_q && kind != u"voice"_q) throw std::runtime_error("Invalid playback type.");
	const auto type = (kind == u"song"_q) ? AudioMsgId::Type::Song : AudioMsgId::Type::Voice;
	const auto player = Media::Player::instance();
	const auto current = player->current(type);
	const auto document = current.audio();
	const auto state = player->getState(type);
	const auto query = command.value(u"method"_q).toString() == u"media.playback"_q;
	if (!document || &document->session() != session.get() || state.id != current) {
		if (query) return QJsonValue(QJsonValue::Null);
		throw std::runtime_error("Track is no longer current for this account.");
	}
	const auto fullId = current.contextId();
	const auto chatId = QString::number(fullId.peer.value);
	const auto documentId = QString::number(document->id);
	const auto frequency = std::max(state.frequency, 1);
	if (query) {
		return QJsonObject{
			{ u"kind"_q, kind }, { u"chat_id"_q, chatId },
			{ u"message_id"_q, qint64(fullId.msg.bare) }, { u"document_id"_q, documentId },
			{ u"position_ms"_q, qint64(1000 * state.position / frequency) },
			{ u"duration_ms"_q, qint64(1000 * state.length / frequency) },
			{ u"playing"_q, Media::Player::ShowPauseIcon(state.state) },
			{ u"buffering"_q, state.waitingForData },
		};
	}
	if (command.value(u"document_id"_q).toString() != documentId
		|| command.value(u"chat_id"_q).toString() != chatId
		|| command.value(u"message_id"_q).toInteger(-1) != fullId.msg.bare) {
		throw std::runtime_error("Playback selection changed.");
	}
	const auto action = command.value(u"action"_q).toString();
	if (action == u"pause"_q) player->pause(type);
	else if (action == u"play"_q) player->play(type);
	else if (action == u"stop"_q) player->stop(type);
	else if (action == u"next"_q) return player->next(type);
	else if (action == u"previous"_q) return player->previous(type);
	else if (action == u"seek"_q) {
		const auto ms = command.value(u"position_ms"_q).toInteger(-1);
		if (ms < 0 || state.length <= 0 || player->isSeeking(type)) {
			throw std::runtime_error("Track is unavailable for seeking.");
		}
		const auto fraction = std::clamp(double(ms) * frequency / 1000. / state.length, 0., 1.);
		player->startSeeking(type);
		player->finishSeeking(type, fraction);
	} else {
		throw std::runtime_error("Unknown player command.");
	}
	return true;
}
} // namespace

struct PluginMedia::LocalTrack {
	base::weak_ptr<Main::Session> session;
	std::unique_ptr<Media::Audio::Track> track;
};

struct PluginMedia::Grant {
	base::weak_ptr<Main::Session> session;
	QString owner;
	crl::time lastRead = crl::now();
	std::unique_ptr<QIODevice> device;
	QString name;
	qint64 size = 0;
	bool claimable = false;
};

PluginMedia::PluginMedia() {
	const auto timer = new QTimer(this);
	timer->setInterval(60000);
	connect(timer, &QTimer::timeout, this, [=] {
		const auto now = crl::now();
		std::erase_if(_tracks, [](const auto &entry) {
			return !entry.second->session || !entry.second->track->isActive();
		});
		std::erase_if(_grants, [=](const auto &entry) {
			return !entry.second->session || now - entry.second->lastRead > 120000;
		});
	});
	timer->start();
}
PluginMedia::~PluginMedia() = default;

bool PluginFilePickerActive() {
	return PickerOpen;
}

void PluginMedia::pick(
		not_null<Main::Session*> session,
		QString installationId,
		QString name,
		const QJsonObject &options,
		Fn<bool()> pending,
		Result reply,
		Error fail) {
	if (PickerOpen || InstallationUiActive() || ProtectedSurfaceExists() || Core::App().passcodeLocked()) {
		throw std::runtime_error(Tr(u"File selection is currently unavailable."_q,
			u"Выбор файла сейчас недоступен."_q).toStdString());
	}
	const auto multiple = options.value(u"multiple"_q).toBool();
	const auto description = options.value(u"title"_q).toString().simplified().left(160);
	const auto filter = options.value(u"filter"_q).toString().left(512);
	const auto owned = std::count_if(_grants.begin(), _grants.end(), [&](const auto &entry) {
		return entry.second->owner == installationId;
	});
	if (owned >= 4 || _grants.size() >= 32) throw std::runtime_error("Too many concurrent file transfers.");
	const auto weak = base::make_weak(session.get());
	const auto guard = QPointer<PluginMedia>(this);
	const auto caption = (multiple
		? Tr(u"Share copies of files with plugin "_q, u"Передать копии файлов плагину "_q)
		: Tr(u"Share a copy of a file with plugin "_q, u"Передать копию файла плагину "_q))
		+ name + u" · "_q + installationId.left(8)
		+ (description.isEmpty() ? QString() : u" — "_q + description);
	PickerOpen = true;
	FileDialog::GetOpenPathChecked(Core::App().getFileDialogParent(), caption,
		filter.isEmpty() ? FileDialog::AllFilesFilter() : filter,
		[=](FileDialog::OpenResult &&result) {
			PickerOpen = false;
			if (!guard || !pending()) return;
			if (!weak || Core::App().passcodeLocked()
				|| ProtectedSurfaceExists() || InstallationUiActive()) {
				fail(Tr(u"The account is closed or the application is locked."_q, u"Аккаунт закрыт или приложение заблокировано."_q));
				return;
			}
			const auto currentOwned = std::count_if(
				guard->_grants.begin(),
				guard->_grants.end(),
				[&](const auto &entry) {
					return entry.second->owner == installationId;
				});
			const auto count = result.remoteContent.isEmpty() ? result.paths.size() : 1;
			if (count <= 0 || currentOwned + count > 4 || guard->_grants.size() + count > 32) {
				fail(Tr(u"Select up to four files at a time."_q, u"Выберите до четырёх файлов за раз."_q));
				return;
			}
			auto selected = QJsonArray();
			auto grants = std::map<QString, std::unique_ptr<Grant>>();
			for (auto i = 0; i != count; ++i) {
				auto grant = std::make_unique<Grant>();
				const auto token = QUuid::createUuid().toString(QUuid::WithoutBraces);
				grant->owner = installationId;
				grant->session = weak;
				const auto info = QFileInfo(result.paths.value(i));
				if (!result.remoteContent.isEmpty()) {
					auto buffer = std::make_unique<QBuffer>();
					buffer->setData(result.remoteContent);
					grant->device = std::move(buffer);
				} else if (info.isFile()) {
					grant->device = std::make_unique<QFile>(info.absoluteFilePath());
				}
				if (!grant->device || !grant->device->open(QIODevice::ReadOnly) || grant->device->isSequential()) {
					fail(Tr(u"Failed to open the selected regular file."_q,
						u"Не удалось открыть выбранный обычный файл."_q));
					return;
				}
				grant->size = grant->device->size();
				selected.push_back(QJsonObject{
					{ u"token"_q, token }, { u"name"_q, info.fileName() }, { u"size"_q, grant->size },
				});
				grants.emplace(token, std::move(grant));
			}
			guard->_grants.merge(grants);
			reply(multiple ? QJsonValue(selected) : selected.at(0));
		}, [=] {
			PickerOpen = false;
			if (!guard || !pending()) return;
			if (!weak || Core::App().passcodeLocked() || ProtectedSurfaceExists()) {
				fail(Tr(u"File selection is currently unavailable."_q, u"Выбор файла сейчас недоступен."_q));
				return;
			}
			reply(QJsonValue(QJsonValue::Null));
		}, [=] {
			return guard && weak && pending() && !Core::App().passcodeLocked()
				&& !ProtectedSurfaceExists() && !InstallationUiActive();
		}, multiple);
}

void PluginMedia::shareOpenedAttachment(not_null<Main::Session*> session,
		const QString &owner, const QString &token, const QString &path) {
	const auto owned = std::count_if(_grants.begin(), _grants.end(), [&](const auto &entry) {
		return entry.second->owner == owner;
	});
	const auto info = QFileInfo(path);
	if (owned >= 4 || _grants.size() >= 32 || !info.isFile() || info.isSymLink()) return;
	auto file = std::make_unique<QFile>(info.absoluteFilePath());
	if (!file->open(QIODevice::ReadOnly) || file->isSequential()) return;
	auto grant = std::make_unique<Grant>();
	grant->session = base::make_weak(session.get());
	grant->owner = owner;
	grant->name = info.fileName();
	grant->size = file->size();
	grant->device = std::move(file);
	grant->claimable = true;
	_grants.emplace(token, std::move(grant));
}

void PluginMedia::local(not_null<Main::Session*> session, const QJsonObject &command,
		Fn<bool()> pending, Result reply, Error fail) {
	const auto key = std::pair(command.value(u"installation_id"_q).toString(),
		QString::number(session->uniqueId()));
	const auto method = command.value(u"method"_q).toString();
	if (method == u"media.local_stop"_q) {
		const auto pending = _pendingPlayback.erase(key);
		const auto active = _tracks.erase(key);
		reply(pending || active);
		return;
	}
	if (Core::App().passcodeLocked() || InstallationUiActive() || ProtectedSurfaceExists()) {
		fail(Tr(u"Local media is unavailable."_q, u"Локальные медиа сейчас недоступны."_q));
		return;
	}
	const auto encoded = command.value(u"data"_q).toString();
	if (encoded.size() > kLocalMediaLimit * 4 / 3) {
		fail(Tr(u"Local media exceeds 12 MiB."_q, u"Локальный файл больше 12 МиБ."_q));
		return;
	}
	auto data = QByteArray::fromBase64(encoded.toLatin1(), QByteArray::AbortOnBase64DecodingErrors);
	if (data.isEmpty() || data.size() > kLocalMediaLimit) {
		fail(Tr(u"Invalid local media."_q, u"Некорректные локальные медиа."_q));
		return;
	}
	const auto position = command.value(u"position_ms"_q).toInteger(0);
	const auto requestId = command.value(u"id"_q).toString();
	if (method == u"media.local_play"_q) _pendingPlayback[key] = requestId;
	const auto guard = QPointer<PluginMedia>(this);
	const auto weak = base::make_weak(session.get());
	crl::async([=, data = std::move(data)]() mutable {
		auto result = QJsonValue();
		auto play = false;
		if (method == u"media.local_frame"_q) {
			const auto image = Media::Video::ExtractFrame(QString(), data, std::max<qint64>(position, 0),
				QSize(1280, 720));
			auto png = QByteArray();
			auto buffer = QBuffer(&png);
			if (!image.isNull() && buffer.open(QIODevice::WriteOnly) && image.save(&buffer, "PNG")) {
				result = QString::fromLatin1(png.toBase64());
			}
		} else {
			const auto information = Probe(data);
			if (method == u"media.local_info"_q) {
				result = information;
			} else if (method == u"media.local_play"_q) {
				const auto duration = information.value(u"duration_ms"_q).toInteger();
				play = information.value(u"kind"_q).toString() == u"audio"_q
					&& duration > 0 && duration <= kLocalAudioDuration;
			}
		}
		crl::on_main([=, data = play ? std::move(data) : QByteArray()] {
			if (!guard) return;
			if (method == u"media.local_play"_q) {
				auto &plays = guard->_pendingPlayback;
				const auto latest = plays.find(key);
				if (latest == end(plays) || latest->second != requestId) {
					if (pending()) reply(false);
					return;
				}
				plays.erase(latest);
			}
			if (!pending()) return;
			if (!weak || Core::App().passcodeLocked()) {
				fail(Tr(u"The account is unavailable."_q, u"Аккаунт недоступен."_q));
				return;
			}
			if (play) {
				auto track = Media::Audio::Current().createTrack();
				track->fillFromData(bytes::make_vector(bytes::make_span(data)));
				if (!track->failed()) {
					guard->_tracks[key] = std::make_unique<LocalTrack>(
						LocalTrack{ weak, std::move(track) });
					guard->_tracks[key]->track->playOnce();
					reply(true);
					return;
				}
			}
			reply(method == u"media.local_play"_q ? QJsonValue(false) : result);
		});
	});
}

QJsonValue PluginMedia::request(not_null<Main::Session*> session, const QJsonObject &command) {
	const auto method = command.value(u"method"_q).toString();
	if (method == u"media.sticker_cache"_q) {
		return StickerCache(*session, command.value(u"kind"_q).toString(),
			command.value(u"set_id"_q).toString().toULongLong());
	}
	const auto cancel = (method == u"media.cancel_download"_q);
	if (method == u"media.downloads"_q || cancel) {
		auto result = QJsonArray();
		for (const auto entry : Core::App().downloadManager().loadingList()) {
			const auto item = entry->object.item;
			if (&item->history()->session() != session.get() || entry->hiddenByView) continue;
			const auto fullId = item->fullId();
			if (cancel) {
				if (entry->done || command.value(u"chat_id"_q).toString() != QString::number(fullId.peer.value)
					|| command.value(u"message_id"_q).toInteger(-1) != fullId.msg.bare
					|| command.value(u"started"_q).toInteger(-1) != entry->started) continue;
				if (entry->externalCancel) {
					Core::App().downloadManager().cancelLoadingExternal(item);
				} else if (const auto document = entry->object.document) {
					document->cancel();
				} else if (const auto photo = entry->object.photo) {
					photo->cancel();
				} else {
					return false;
				}
				return true;
			}
			result.push_back(QJsonObject{
				{ u"chat_id"_q, QString::number(fullId.peer.value) },
				{ u"message_id"_q, qint64(fullId.msg.bare) },
				{ u"started"_q, qint64(entry->started) },
				{ u"transferred"_q, qint64(entry->ready) },
				{ u"size"_q, qint64(entry->total) }, { u"done"_q, entry->done },
			});
		}
		if (cancel) return false;
		return result;
	} else if (method == u"media.playback"_q || method == u"media.control"_q) {
		return Playback(session, command);
	}
	const auto i = _grants.find(command.value(u"token"_q).toString());
	if (i == end(_grants) || i->second->session.get() != session.get()
		|| i->second->owner != command.value(u"installation_id"_q).toString()) {
		throw std::runtime_error("Selected file is unavailable.");
	}
	auto &grant = *i->second;
	grant.lastRead = crl::now();
	if (method == u"media.claim_open"_q && grant.claimable) {
		grant.claimable = false;
		return QJsonObject{
			{ u"token"_q, i->first }, { u"name"_q, grant.name }, { u"size"_q, grant.size },
		};
	}
	if (method == u"media.release"_q) {
		_grants.erase(i);
		return true;
	} else if (method == u"media.read"_q && !grant.claimable) {
		const auto count = std::min<qint64>(kReadSize, grant.size - grant.device->pos());
		if (count <= 0) throw std::runtime_error("Selected file is exhausted.");
		const auto bytes = grant.device->read(count);
		if (bytes.size() != count) throw std::runtime_error("Selected file changed.");
		return QString::fromLatin1(bytes.toBase64());
	}
	throw std::runtime_error("Unknown media operation.");
}

void PluginMedia::remove(const QString &installationId) {
	std::erase_if(_tracks, [&](const auto &entry) { return entry.first.first == installationId; });
	std::erase_if(_pendingPlayback, [&](const auto &entry) { return entry.first.first == installationId; });
	std::erase_if(_grants, [&](const auto &entry) { return entry.second->owner == installationId; });
}
} // namespace Ovygram
