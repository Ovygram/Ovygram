#include "api/api_plugins.h"

#include "boxes/peer_list_box.h"
#include "boxes/peer_list_controllers.h"
#include "ui/layers/box_content.h"

#include "ovygram/telemetry.h"
#include "webview/webview_embed.h"
#include "ovygram/plugin_install.h"
#include "ovygram/plugin_list_view.h"
#include "ovygram/plugin_updates.h"
#include "settings/sections/settings_plugins.h"

#include "api/api_text_entities.h"
#include "window/themes/window_theme.h"
#include "ui/style/style_core.h"
#include "api/api_updates.h"
#include "apiwrap.h"
#include "core/application.h"
#include "core/core_settings.h"
#include "boxes/abstract_box.h"
#include "ovygram/i18n_rpl.h"
#include "ovygram/protected_ui.h"
#include "ovygram/plugin_proxy_view.h"
#include "ui/layers/generic_box.h"
#include "core/plugin_runtime.h"
#include "data/data_channel.h"
#include "data/data_document.h"
#include "data/data_media_types.h"
#include "data/data_peer.h"
#include "data/data_photo.h"
#include "data/data_session.h"
#include "data/data_stories.h"
#include "data/data_user.h"
#include "dialogs/dialogs_key.h"
#include "history/history.h"
#include "history/history_item.h"
#include "history/history_item_components.h"
#include "main/main_account.h"
#include "main/main_domain.h"
#include "main/main_session.h"
#include "mtproto/facade.h"
#include "ovygram/plugin_commands.h"
#include "ovygram/plugin_elements.h"
#include "ovygram/plugin_menus.h"
#include "ovygram/plugin_actions.h"
#include "ovygram/plugin_native.h"
#include "ovygram/plugin_ui.h"
#include "ovygram/plugin_media.h"
#include "ovygram/plugin_widgets.h"
#include "ui/image/image_location.h"
#include "ui/toast/toast.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"

#include <QtCore/QFileInfo>
#include <QtCore/QJsonDocument>
#include <QtCore/QUuid>
#include <QtCore/QPointer>
#include <QtCore/QThread>
#include <QtGui/QGuiApplication>
#include <QtCore/QTimer>
#include <algorithm>
#include <cstring>
#include <set>
#include <stdexcept>

namespace Api {
namespace {

constexpr auto kMaximumPayload = 64 * 1024 * 1024;

// Whether messages returned by this request belong to the chat history.
[[nodiscard]] bool LocalHistoryRequest(const QByteArray &data) {
	if (data.size() < int(sizeof(mtpTypeId))) {
		return false;
	}
	const auto type = *reinterpret_cast<const mtpTypeId*>(data.constData());
	switch (type) {
	case mtpc_messages_getScheduledHistory:
	case mtpc_messages_getScheduledMessages:
	case mtpc_messages_getQuickReplyMessages:
		return false;
	}
	return true;
}

class HookCancellation final : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

QString AccountId(const Main::Session &session) {
	return QString::number(session.uniqueId());
}

template <typename Value>
QString Encode(const Value &value) {
	auto buffer = mtpBuffer();
	value.template write<mtpBuffer>(buffer);
	return QString::fromLatin1(QByteArray(
		reinterpret_cast<const char*>(buffer.constData()),
		buffer.size() * sizeof(mtpPrime)).toBase64());
}

QByteArray Decode(const QJsonValue &value) {
	const auto data = QByteArray::fromBase64(
		value.toString().toLatin1(),
		QByteArray::AbortOnBase64DecodingErrors);
	if (data.isEmpty() || data.size() > kMaximumPayload || data.size() % 4) {
		throw std::runtime_error("Invalid TL payload.");
	}
	return data;
}

mtpBuffer Buffer(const QByteArray &data) {
	auto result = mtpBuffer(data.size() / sizeof(mtpPrime));
	memcpy(result.data(), data.constData(), data.size());
	return result;
}

QJsonObject Chat(Main::Session &session, not_null<PeerData*> peer) {
	return {
		{ u"account_id"_q, AccountId(session) },
		{ u"id"_q, QString::number(peer->id.value) },
		{ u"name"_q, peer->name() },
		{ u"input_peer"_q, Encode(peer->input()) },
		{ u"kind"_q, peerIsChannel(peer->id)
			? u"channel"_q : peerIsChat(peer->id) ? u"chat"_q : u"user"_q },
	};
}

class PluginPeerPicker final : public ChatsListBoxController {
public:
	PluginPeerPicker(
		not_null<Main::Session*> session,
		QStringList kinds,
		std::set<PeerListRowId> selected,
		bool multiple,
		Fn<void(not_null<PeerData*>)> choose,
		QString title)
	: ChatsListBoxController(session)
	, _session(session)
	, _kinds(std::move(kinds))
	, _preselected(std::move(selected))
	, _multiple(multiple)
	, _choose(std::move(choose))
	, _title(std::move(title)) {
	}

	Main::Session &session() const override {
		return *_session;
	}

	void rowClicked(not_null<PeerListRow*> row) override {
		if (_multiple) {
			const auto checked = row->checked();
			if (checked || delegate()->peerListSelectedRowsCount() < 100) {
				delegate()->peerListSetRowChecked(row, !checked);
			}
		} else {
			const auto choose = _choose;
			choose(row->peer());
		}
	}

protected:
	std::unique_ptr<Row> createRow(not_null<History*> history) override {
		const auto peer = history->peer;
		const auto kind = peer->isBot() ? u"bot"_q
			: peer->isUser() ? u"user"_q
			: peer->isBroadcast() ? u"channel"_q : u"group"_q;
		if (!_kinds.contains(kind)) return nullptr;
		const auto id = peer->id.value;
		if (_multiple && _preselected.contains(id)) {
			const auto alive = std::weak_ptr<int>(_alive);
			QTimer::singleShot(0, QCoreApplication::instance(), [=, this] {
				if (!alive.expired()) {
					if (const auto row = delegate()->peerListFindRow(id)) {
						updateRowHook(static_cast<Row*>(row));
					}
				}
			});
		}
		return std::make_unique<Row>(history);
	}

	void prepareViewHook() override {
		delegate()->peerListSetTitle(rpl::single(_title));
	}

	void updateRowHook(not_null<Row*> row) override {
		if (_multiple && _preselected.erase(row->id())) {
			delegate()->peerListSetRowChecked(row, true);
		}
	}

private:
	const not_null<Main::Session*> _session;
	const QStringList _kinds;
	std::set<PeerListRowId> _preselected;
	const bool _multiple;
	const Fn<void(not_null<PeerData*>)> _choose;
	const QString _title;
	const std::shared_ptr<int> _alive = std::make_shared<int>(0);
};

QJsonObject Message(Main::Session &session, not_null<HistoryItem*> item) {
	auto result = QJsonObject{
		{ u"account_id"_q, AccountId(session) },
		{ u"id"_q, double(item->id.bare) },
		{ u"chat_id"_q, QString::number(item->history()->peer->id.value) },
		{ u"text"_q, item->originalText().text },
		{ u"date"_q, double(item->date()) },
		{ u"outgoing"_q, item->out() },
	};
	if (const auto edited = item->Get<HistoryMessageEdited>(); edited && edited->date) {
		result.insert(u"edit_date"_q, double(edited->date));
	}
	const auto media = item->media();
	if (!media) {
		return result;
	}
	if (const auto document = media->document()) {
		const auto location = document->videoPreloadLocation();
		if (location.valid()) {
			result.insert(u"attachment"_q, QJsonObject{
				{ u"location"_q, Encode(location.tl(session.userId())) },
				{ u"dc_id"_q, location.dcId() },
				{ u"size"_q, double(document->size) },
				{ u"id"_q, QString::number(document->id) },
				{ u"name"_q, document->filename() },
				{ u"mime_type"_q, document->mimeString() },
			});
		}
	} else if (const auto photo = media->photo()) {
		const auto &file = photo->location(Data::PhotoSize::Large).file();
		if (const auto location = std::get_if<StorageFileLocation>(&file.data)) {
			if (location->valid()) {
				result.insert(u"attachment"_q, QJsonObject{
					{ u"location"_q, Encode(location->tl(session.userId())) },
					{ u"dc_id"_q, location->dcId() },
					{ u"size"_q, photo->imageByteSize(Data::PhotoSize::Large) },
					{ u"name"_q, QString::number(photo->id) + u".jpg"_q },
					{ u"mime_type"_q, u"image/jpeg"_q },
				});
			}
		}
	}
	return result;
}

QJsonObject RpcError(const MTP::Error &error) {
	return {
		{ u"code"_q, error.code() },
		{ u"name"_q, error.type() },
		{ u"description"_q, error.description() },
	};
}

auto PluginProxyIndicator = rpl::variable<QString>();

} // namespace

rpl::producer<QString> PluginProxyIndicatorValue() {
	return PluginProxyIndicator.value();
}

PluginClient::PluginClient(not_null<Core::PluginRuntime*> runtime)
: _runtime(runtime)
, _media(std::make_unique<Ovygram::PluginMedia>()) {
	Core::App().proxyChanges() | rpl::on_next([=] {
		if (!Core::App().settings().proxy().temporaryProxy()) {
			const auto route = u"default"_q;
			if (_activeProxyTokens.erase(route)) {
				_activeProxyLabels.erase(route);
				try {
					auto saved = dispatch({ { u"action"_q, u"proxy_routes"_q } }).toObject();
					saved.remove(route);
					dispatch({ { u"action"_q, u"save_proxy_routes"_q }, { u"routes"_q, saved } });
				} catch (const std::exception &error) {
					LOG(("Ovygram proxy selection: %1").arg(QString::fromUtf8(error.what())));
				}
				updateProxyIndicator();
			}
		}
	}, _lifetime);
	Core::App().domain().accountsChanges(
	) | rpl::on_next([=] { watchAccounts(); }, _lifetime);
	Core::App().domain().activeSessionChanges(
	) | rpl::on_next([=](Main::Session *session) {
		if (session) {
			emitEvent({
				{ u"point"_q, u"account_changed"_q },
				{ u"account_id"_q, AccountId(*session) },
			});
		}
	}, _lifetime);
	watchAccounts();
	connect(qGuiApp, &QGuiApplication::applicationStateChanged, this, [=](Qt::ApplicationState state) {
		postLocalEvent(PluginEventBit::AppState, {
			{ u"point"_q, u"app_state_changed"_q },
			{ u"account_id"_q, QString() },
			{ u"details"_q, QJsonObject{ { u"state"_q,
				state == Qt::ApplicationActive ? u"active"_q : u"inactive"_q } } },
		});
	});
	style::PaletteChanged() | rpl::on_next([=] {
		if (!observes(PluginEventBit::Theme)) return;
		const auto active = Core::App().domain().started()
			? Core::App().domain().active().maybeSession() : nullptr;
		if (active) postLocalEvent(PluginEventBit::Theme, {
			{ u"point"_q, u"theme_changed"_q }, { u"account_id"_q, AccountId(*active) },
			{ u"details"_q, QJsonObject{ { u"night"_q, Window::Theme::IsNightMode() } } },
		});
	}, _lifetime);
	Ovygram::Menus::SetDescriber([](
			Main::Session &session,
			PeerData *peer,
			HistoryItem *item) {
		auto result = QJsonObject();
		if (peer) {
			result.insert(u"chat"_q, Chat(session, peer));
		}
		if (item) {
			result.insert(u"message"_q, Message(session, item));
		}
		return result;
	});
	Ovygram::Menus::SetOpener([this](QJsonObject request) -> QJsonObject {
		if (Core::App().passcodeLocked()
			|| Core::App().screenIsLocked()
			|| Ovygram::InstallationUiActive()
			|| Ovygram::ProtectedSurfaceExists()
			|| !QCoreApplication::instance()
			|| QThread::currentThread() != QCoreApplication::instance()->thread()) {
			return {};
		}
		try {
			return dispatch({
				{ u"action"_q, u"menu_open"_q },
				{ u"request"_q, std::move(request) },
			}).toObject();
		} catch (const std::exception &error) {
			LOG(("Ovygram menu open: %1").arg(QString::fromUtf8(error.what())));
			return {};
		}
	});
	_ui = std::make_unique<Ovygram::PluginUi>([=](QJsonObject event) {
		try {
			dispatch({
				{ u"action"_q, u"ui_event"_q },
				{ u"event"_q, event },
			});
		} catch (const std::exception &error) {
			LOG(("Ovygram UI event: %1").arg(QString::fromUtf8(error.what())));
		}
	});
	const auto pushLanguage = [=](bool emit) {
		try {
			dispatch({
				{ u"action"_q, u"set_language"_q },
				{ u"language"_q, Ovygram::I18n::Language() },
				{ u"base_language"_q, Ovygram::I18n::BaseLanguage() },
			});
		} catch (const std::exception &error) {
			LOG(("Ovygram language sync: %1").arg(QString::fromUtf8(error.what())));
		}
		updateProxyIndicator();
		if (!emit || !observes(PluginEventBit::Language)) {
			return;
		}
		const auto active = Core::App().domain().started()
			? Core::App().domain().active().maybeSession() : nullptr;
		postLocalEvent(PluginEventBit::Language, {
			{ u"point"_q, u"language_changed"_q },
			{ u"account_id"_q, active ? AccountId(*active) : QString() },
			{ u"details"_q, QJsonObject{
				{ u"language"_q, Ovygram::I18n::Language() },
				{ u"base_language"_q, Ovygram::I18n::BaseLanguage() },
				{ u"ui_language"_q, Ovygram::I18n::UiLanguage() },
			} },
		});
	};
	pushLanguage(false);
	Ovygram::I18n::LanguageChanges() | rpl::on_next([=](const QString &) {
		pushLanguage(true);
	}, _lifetime);
	_runtime->setClient([=](const std::string &request) {
		const auto data = QByteArray::fromStdString(request);
		crl::on_main(this, [=] { receive(data); });
	});
	Ovygram::SetPluginUpdateDismissCallback(crl::guard(this, [=] {
		try {
			dispatch({ { u"action"_q, u"dismiss_update_notification"_q } });
			Ovygram::SetPluginUpdateNotification(dispatch(
				{ { u"action"_q, u"distribution_status"_q } }).toObject().value(u"notification"_q).toObject());
		} catch (const std::exception &error) {
			notifyHookError(QString::fromUtf8(error.what()));
		}
	}));
	const auto registryTimer = new QTimer(this);
	connect(registryTimer, &QTimer::timeout, this, [=] {
		if (Ovygram::InstallationUiActive()) return;
		try {
			for (const auto &notice : dispatch({ { u"action"_q, u"poll"_q } }).toArray()) {
				notifyHookError(notice.toString());
			}
			Ovygram::SetPluginUpdateNotification(dispatch(
				{ { u"action"_q, u"distribution_status"_q } }).toObject().value(u"notification"_q).toObject());
		} catch (const std::exception &error) {
			LOG(("Ovygram registry: %1").arg(QString::fromUtf8(error.what())));
		}
	});
	registryTimer->start(1000);
	try {
		const auto snapshot = dispatch({ { u"action"_q, u"snapshot"_q } }).toObject();
		if (snapshot.value(u"recovery"_q).toBool()
			&& !snapshot.value(u"disabled"_q).toBool()
			&& !snapshot.value(u"restart_required"_q).toBool()) {
			const auto promptTimer = new QTimer(this);
			connect(promptTimer, &QTimer::timeout, this, [=] {
				if (Core::App().passcodeLocked()
					|| Core::App().screenIsLocked()
					|| Ovygram::InstallationUiActive()) {
					return;
				}
				const auto window = Core::App().activeWindow();
				const auto controller = window ? window->sessionController() : nullptr;
				if (!controller) {
					return;
				}
				promptTimer->stop();
				promptTimer->deleteLater();
				const auto weak = base::make_weak(controller);
				controller->show(Box([weak](not_null<Ui::GenericBox*> box) {
					Ovygram::ProtectSurface(box);
					Ovygram::BuildSafeModeStartupBox(box, [weak] {
						if (const auto current = weak.get()) {
							current->showSettings(::Settings::PluginsId());
						}
					});
				}));
			});
			promptTimer->start(250);
		}
	} catch (const std::exception &error) {
		LOG(("Ovygram startup recovery check: %1").arg(QString::fromUtf8(error.what())));
	}
}

PluginClient::~PluginClient() {
	PluginProxyIndicator = QString();
	Ovygram::Menus::SetOpener({});
	Ovygram::SetPluginUpdateDismissCallback({});
	Ovygram::SetPluginUpdateNotification({});
	try {
		_runtime->setClient({});
	} catch (...) {
	}
	while (!_pending.empty()) {
		cancel(_pending.begin()->first);
	}
}

void PluginClient::watchAccounts() {
	_accountLifetime.destroy();
	for (const auto &entry : Core::App().domain().accounts()) {
		entry.account->sessionChanges(
		) | rpl::on_next([=] { synchronize(); }, _accountLifetime);
	}
	synchronize();
}

void PluginClient::synchronize() {
	auto current = std::map<QString, base::weak_ptr<Main::Session>>();
	for (const auto &entry : Core::App().domain().accounts()) {
		if (const auto session = entry.account->maybeSession()) {
			current.emplace(AccountId(*session), base::make_weak(session));
		}
	}
	auto lost = std::vector<QString>();
	for (const auto &[id, request] : _pending) {
		const auto replacement = current.find(request.accountId);
		if (!request.session || replacement == current.end()
			|| replacement->second.get() != request.session.get()) {
			lost.push_back(id);
		}
	}
	for (const auto &id : lost) {
		fail(id, u"ACCOUNT_CLOSED"_q, Ovygram::Tr(
			u"The account was closed during the request."_q,
			u"Аккаунт закрыт во время запроса."_q));
		cancel(id);
	}
	auto changedAccounts = std::set<QString>();
	for (const auto &[id, session] : _sessions) {
		changedAccounts.insert(id);
	}
	for (const auto &[id, session] : current) {
		changedAccounts.insert(id);
	}
	_sessions = std::move(current);
	for (const auto &id : changedAccounts) {
		emitEvent({ { u"point"_q, u"accounts_changed"_q }, { u"account_id"_q, id } });
	}
}

Main::Session *PluginClient::session(const QString &accountId) const {
	const auto found = _sessions.find(accountId);
	return found == _sessions.end() ? nullptr : found->second.get();
}

Main::Session *PluginClient::session(MTP::Instance *instance) const {
	for (const auto &[id, weak] : _sessions) {
		if (weak && &weak->mtp() == instance) {
			return weak.get();
		}
	}
	return nullptr;
}

QJsonValue PluginClient::dispatch(QJsonObject request) {
	if (Ovygram::InstallationUiActive()) {
		const auto action = request.value(u"action"_q).toString();
		if (action == u"client_action"_q || action == u"menu_open"_q) {
			return QJsonObject();
		} else if (action == u"native_hook"_q) {
			const auto original = request.value(u"request"_q).toObject();
			return QJsonObject{ { u"data"_q, original.value(u"data"_q) }, { u"error"_q, original.value(u"error"_q) } };
		} else if (action == u"client_event"_q || action == u"ui_event"_q || action == u"ui_execute"_q) {
			return QJsonValue();
		}
	}
	const auto response = _runtime->dispatch(
		QJsonDocument(request).toJson(QJsonDocument::Compact).toStdString());
	const auto value = QJsonDocument::fromJson(QByteArray::fromStdString(response)).object();
	if (!value.contains(u"result"_q)) {
		const auto error = value.value(u"error"_q).toString().toStdString();
		if (value.value(u"cancelled"_q).toBool()) {
			throw HookCancellation(error);
		}
		throw std::runtime_error(error);
	}
	return value.value(u"result"_q);
}

// reply() and fail() run from Qt, rpl and MTP callbacks, and from the catch
// block of receive(), where an exception would terminate the client.
void PluginClient::reply(const QString &id, QJsonValue result) {
	try {
		dispatch({
			{ u"action"_q, u"client_reply"_q },
			{ u"request"_q, QJsonObject{ { u"id"_q, id }, { u"result"_q, result } } },
		});
	} catch (const std::exception &error) {
		LOG(("Ovygram reply: %1").arg(QString::fromUtf8(error.what())));
	}
}

void PluginClient::fail(
		const QString &id,
		const QString &name,
		const QString &description,
		int code) {
	try {
		dispatch({
			{ u"action"_q, u"client_reply"_q },
			{ u"request"_q, QJsonObject{
				{ u"id"_q, id },
				{ u"error"_q, QJsonObject{
					{ u"code"_q, code },
					{ u"name"_q, name },
					{ u"description"_q, description },
				} },
			} },
		});
	} catch (const std::exception &error) {
		LOG(("Ovygram reply: %1").arg(QString::fromUtf8(error.what())));
	}
}

void PluginClient::setProxyRoute(const QString &route, const QJsonObject &offer) {
	const auto web = (route == u"pages"_q || route == u"mini_apps"_q);
	const auto validRoute = (route == u"default"_q
		|| route == u"api"_q
		|| route == u"files"_q
		|| web);
	if (!validRoute) {
		throw std::runtime_error("Unknown proxy route.");
	}
	auto proxy = std::optional<MTP::ProxyData>();
	auto token = QString();
	auto label = QString();
	if (!offer.isEmpty()) {
		const auto port = offer.value(u"port"_q).toInt();
		const auto user = offer.value(u"user"_q).toString();
		const auto password = offer.value(u"password"_q).toString();
		if (port < 1024 || port > 65535
			|| !offer.value(u"routes"_q).toArray().contains(route)
			|| offer.value(u"protocol"_q).toString() != (web ? u"http"_q : u"socks5"_q)
			|| (web && (user.isEmpty() || password.isEmpty()))) {
			throw std::runtime_error("Invalid local proxy offer.");
		}
		proxy.emplace();
		proxy->type = web ? MTP::ProxyData::Type::Http : MTP::ProxyData::Type::Socks5;
		proxy->host = u"127.0.0.1"_q;
		proxy->port = port;
		proxy->user = user;
		proxy->password = password;
		token = offer.value(u"token"_q).toString();
		const auto rawLabel = offer.value(u"label"_q).toString();
		label = rawLabel.isEmpty() ? Ovygram::Tr(u"Plugin proxy"_q, u"Прокси плагина"_q) : rawLabel;
	}
	if (route == u"default"_q) {
		Core::App().setPluginProxy(proxy);
	} else if (route == u"api"_q || route == u"files"_q) {
		Core::App().setPluginSessionProxy(route == u"files"_q, proxy);
	} else if (web) {
		const auto category = (route == u"pages"_q)
			? Webview::ProxyScope::Page : Webview::ProxyScope::MiniApp;
		auto local = Webview::LocalProxy();
		if (proxy) {
			local.port = proxy->port;
			local.user = proxy->user.toStdString();
			local.password = proxy->password.toStdString();
		}
		Webview::SetLocalProxy(category, std::move(local));
	}
	if (proxy) {
		_activeProxyTokens[route] = std::move(token);
		_activeProxyLabels[route] = std::move(label);
	} else {
		_activeProxyTokens.erase(route);
		_activeProxyLabels.erase(route);
	}
	updateProxyIndicator();
}

void PluginClient::updateProxyIndicator() {
	if (_activeProxyLabels.empty()) {
		PluginProxyIndicator = QString();
		return;
	}
	const auto &label = _activeProxyLabels.begin()->second;
	const auto same = std::all_of(_activeProxyLabels.begin(), _activeProxyLabels.end(), [&](const auto &entry) {
		return entry.second == label;
	});
	PluginProxyIndicator = same
		? (label + Ovygram::Tr(u" · active"_q, u" · активен"_q))
		: Ovygram::Tr(u"Plugin proxies active"_q, u"Прокси плагинов активны"_q);
}

QJsonArray PluginClient::proxyOffers() {
	const auto offers = dispatch({ { u"action"_q, u"proxy_offers"_q } }).toArray();
	const auto active = _activeProxyTokens;
	for (const auto &[route, token] : active) {
		try {
			if (route == u"default"_q && !Core::App().settings().proxy().temporaryProxy()) {
				setProxyRoute(route, {});
			} else if (std::none_of(offers.begin(), offers.end(), [&](const QJsonValue &value) {
				return value.toObject().value(u"token"_q).toString() == token;
			})) {
				setProxyRoute(route, {});
			}
		} catch (const std::exception &error) {
			LOG(("Ovygram proxy clear (%1): %2").arg(route, QString::fromUtf8(error.what())));
		}
	}
	const auto saved = dispatch({ { u"action"_q, u"proxy_routes"_q } }).toObject();
	for (auto i = saved.begin(); i != saved.end(); ++i) {
		const auto route = i.key();
		if (_activeProxyTokens.contains(route)) continue;
		const auto owner = i.value().toString();
		for (const auto &value : offers) {
			const auto offer = value.toObject();
			if (offer.value(u"restore"_q).toBool()
				&& offer.value(u"owner"_q).toString() == owner
				&& offer.value(u"routes"_q).toArray().contains(route)) {
				try {
					setProxyRoute(route, offer);
				} catch (const std::exception &error) {
					LOG(("Ovygram proxy restore (%1): %2").arg(route, QString::fromUtf8(error.what())));
				}
				break;
			}
		}
	}
	return offers;
}

void PluginClient::showPluginProxies(Fn<void()> onClosed) {
	const auto guard = QPointer(this);
	Ui::show(Box([=](not_null<Ui::GenericBox*> box) {
		Ovygram::ProtectSurface(box);
		if (onClosed && guard) {
			connect(box.get(), &QObject::destroyed, guard.data(), [=] {
				if (guard) {
					QTimer::singleShot(0, guard.data(), onClosed);
				}
			});
		}
		const auto window = Core::App().activePrimaryWindow();
		const auto preferredWidth = style::ConvertScale(600);
		const auto width = window
			? std::min(preferredWidth, std::max(window->widget()->width() - style::ConvertScale(32), 1))
			: preferredWidth;
		Ovygram::SetupPluginProxyBox(box, width, [=] {
			auto result = Ovygram::ProxyViewState();
			if (!guard) {
				return result;
			}
			result.offers = guard->proxyOffers();
			result.saved = guard->dispatch({ { u"action"_q, u"proxy_routes"_q } }).toObject();
			for (const auto &[route, token] : guard->_activeProxyTokens) {
				const auto offer = std::find_if(result.offers.begin(), result.offers.end(),
					[&](const QJsonValue &value) {
						return value.toObject().value(u"token"_q).toString() == token;
					});
				if (offer != result.offers.end()) {
					result.active.emplace(route, Ovygram::PluginProxyLabel((*offer).toObject()));
				}
			}
			return result;
		}, [=](const QString &route, const QJsonObject &offer) {
			if (!guard) {
				return;
			}
			if (route.isEmpty()) {
				const auto active = guard->_activeProxyTokens;
				for (const auto &[key, token] : active) {
					guard->setProxyRoute(key, {});
				}
			} else {
				guard->setProxyRoute(route, offer);
			}
			auto saved = guard->dispatch({ { u"action"_q, u"proxy_routes"_q } }).toObject();
			if (route.isEmpty()) {
				saved = QJsonObject();
			} else if (offer.isEmpty()) {
				saved.remove(route);
			} else {
				saved.insert(route, offer.value(u"owner"_q));
			}
			guard->dispatch({ { u"action"_q, u"save_proxy_routes"_q }, { u"routes"_q, saved } });
		});
	}), Ui::LayerOption::KeepOther);
}

void PluginClient::receive(const QByteArray &request) {
	const auto command = QJsonDocument::fromJson(request).object();
	const auto id = command.value(u"id"_q).toString();
	try {
		if (id.isEmpty() || request.size() > kMaximumPayload) {
			throw std::runtime_error("Invalid client command.");
		}
		const auto method = command.value(u"method"_q).toString();
		if (method == u"telemetry.host_started"_q) {
			Ovygram::Telemetry::PluginHostStarted();
			return;
		} else if (method == u"telemetry.host_failed"_q) {
			Ovygram::Telemetry::PluginHostFailed();
			return;
		}
		if (Ovygram::InstallationUiActive() && method != u"ui.close_plugin"_q
			&& method != u"ui.action.remove"_q
			&& (method.startsWith(u"ui."_q) || method.startsWith(u"native."_q)
				|| method.startsWith(u"widgets."_q) || method.startsWith(u"compose."_q)
				|| method.startsWith(u"actions."_q)
				|| method == u"python_ui"_q)) {
			if (method == u"python_ui"_q) {
				fail(id, u"PLUGIN_UI_SUSPENDED"_q, Ovygram::Tr(
					u"Plugin UI access is suspended during installation."_q,
					u"Во время установки интерфейс недоступен для плагинов."_q));
				return;
			}
			throw std::runtime_error("Plugin UI access is suspended during installation.");
		}
		if (method == u"ui.close_plugin"_q) {
			_media->remove(command.value(u"installation_id"_q).toString());
		}
		if (method.startsWith(u"ui."_q)) {
			try {
				_ui->handle(command);
			} catch (const std::exception &error) {
				dispatch({
					{ u"action"_q, u"ui_event"_q },
					{ u"event"_q, QJsonObject{
						{ u"installation_id"_q, command.value(u"installation_id"_q) },
						{ u"object_id"_q, command.value(u"object_id"_q) },
						{ u"type"_q, u"error"_q },
						{ u"value"_q, QString::fromUtf8(error.what()) },
						{ u"closed"_q, method == u"ui.show"_q },
					} },
				});
			}
			return;
		}
		if (method == u"proxy.refresh"_q) {
			proxyOffers();
			return;
		}
		if (method == u"commands.refresh"_q) {
			// Sent by the manager itself: suggestions of a plugin arrived.
			Ovygram::Commands::Refresh();
			return;
		}
		if (method == u"cancel"_q) {
			const auto pending = _pending.find(id);
			if (pending != _pending.end()
				&& pending->second.installationId == command.value(u"installation_id"_q).toString()) {
				cancel(id);
			}
			return;
		}
		if (!dispatch({
				{ u"action"_q, u"client_pending"_q },
				{ u"request_id"_q, id },
				{ u"installation_id"_q, command.value(u"installation_id"_q) },
			}).toBool()) {
			return;
		}
		if (method.startsWith(u"helper."_q)) {
			const auto owner = command.value(u"installation_id"_q).toString();
			if (method == u"helper.open_proxy_settings"_q) {
				const auto window = Core::App().activePrimaryWindow();
				if (!window || Core::App().passcodeLocked()
					|| Ovygram::ProtectedSurfaceExists()
					|| Ovygram::InstallationUiActive()) {
					throw std::runtime_error("Proxy settings are unavailable during protected UI.");
				}
				window->activate();
				if (command.value(u"params"_q).toObject().value(u"wait_until_closed"_q).toBool()) {
					showPluginProxies([=, this] { reply(id, true); });
				} else {
					showPluginProxies();
					reply(id, true);
				}
			} else if (method == u"helper.proxy_active"_q) {
				const auto offers = proxyOffers();
				reply(id, std::any_of(offers.begin(), offers.end(), [&](const QJsonValue &value) {
					const auto offer = value.toObject();
					const auto route = command.value(u"params"_q).toObject().value(u"route"_q).toString();
					return offer.value(u"owner"_q).toString() == owner
						&& std::any_of(_activeProxyTokens.begin(), _activeProxyTokens.end(), [&](const auto &entry) {
							return (route.isEmpty() || route == entry.first)
								&& offer.value(u"token"_q).toString() == entry.second;
						});
				}));
			} else {
				reply(id, dispatch({
					{ u"action"_q, u"helper_command"_q },
					{ u"installation_id"_q, owner },
					{ u"operation"_q, method.mid(7) },
					{ u"params"_q, command.value(u"params"_q).toObject() },
				}));
			}
			return;
		}
		if (method.startsWith(u"compose."_q)) {
			reply(id, Ovygram::Elements::Request(command));
			return;
		} else if (method.startsWith(u"widgets."_q)) {
			reply(id, Ovygram::Widgets::Request(command));
			return;
		} else if (method.startsWith(u"native."_q)) {
			reply(id, Ovygram::Native::Request(command));
			return;
		} else if (method == u"python_ui"_q) {
			reply(id, dispatch({
				{ u"action"_q, u"ui_execute"_q },
				{ u"call_id"_q, command.value(u"call_id"_q) },
			}));
			return;
		} else if (method == u"actions.configure"_q) {
			if (Core::App().passcodeLocked()) {
				throw std::runtime_error("Actions are unavailable while locked.");
			}
			reply(id, Ovygram::Actions::ConfigureOwned(command.value(u"installation_id"_q).toString(),
				command.value(u"rule_id"_q).toString()));
			return;
		} else if (method == u"actions.register"_q) {
			if (Core::App().passcodeLocked()) {
				throw std::runtime_error("Actions are unavailable while locked.");
			}
			Ovygram::Actions::Register(command);
			reply(id, true);
			return;
		} else if (method == u"accounts"_q) {
			auto accounts = QJsonArray();
			const auto active = Core::App().domain().started()
				? Core::App().domain().active().maybeSession()
				: nullptr;
			for (const auto &[accountId, weak] : _sessions) {
				if (weak) {
					accounts.push_back(QJsonObject{
						{ u"id"_q, accountId },
						{ u"user_id"_q, QString::number(weak->userId().bare) },
						{ u"name"_q, weak->user()->name() },
						{ u"active"_q, weak.get() == active },
						{ u"test_mode"_q, weak->isTestMode() },
					});
				}
			}
			reply(id, accounts);
			return;
		}
		const auto accountId = command.value(u"account_id"_q).toString();
		const auto owner = session(accountId);
		if (!owner || owner->account().loggingOut()) {
			fail(id, u"ACCOUNT_CLOSED"_q, Ovygram::Tr(
				u"The account is unavailable."_q,
				u"Аккаунт недоступен."_q));
			return;
		}
		if (method == u"pick_chats"_q) {
			if (Core::App().passcodeLocked() || Ovygram::ProtectedSurfaceExists()
				|| Ovygram::InstallationUiActive()) {
				throw std::runtime_error(Ovygram::Tr(u"Chat selection is unavailable."_q,
					u"Выбор чата сейчас недоступен."_q).toStdString());
			}
			auto window = static_cast<Window::SessionController*>(nullptr);
			for (const auto item : Core::App().windowStack()) {
				const auto controller = item->sessionController();
				if (controller && &controller->session() == owner) {
					window = controller;
					break;
				}
			}
			if (!window) {
				throw std::runtime_error(Ovygram::Tr(u"Open a window for this account."_q,
					u"Откройте окно этого аккаунта."_q).toStdString());
			}
			const auto installation = command.value(u"installation_id"_q).toString();
			const auto plugin = dispatch({ { u"action"_q, u"installation_plugin_id"_q },
				{ u"installation_id"_q, installation } }).toString();
			const auto multiple = command.value(u"multiple"_q).toBool();
			auto kinds = QStringList();
			for (const auto value : command.value(u"kinds"_q).toArray()) {
				const auto kind = value.toString();
				if (kind == u"user"_q || kind == u"bot"_q || kind == u"group"_q || kind == u"channel"_q) {
					kinds.push_back(kind);
				}
			}
			auto selected = std::set<PeerListRowId>();
			for (const auto value : command.value(u"selected"_q).toArray()) {
				if (selected.size() >= 100) break;
				const auto peerId = value.toString().toULongLong();
				if (peerId) selected.insert(peerId);
			}
			const auto weak = base::make_weak(owner);
			const auto ref = std::make_shared<base::weak_qptr<Ui::BoxContent>>();
			const auto done = std::make_shared<bool>(false);
			const auto complete = [=](const std::vector<not_null<PeerData*>> &peers) {
				if (std::exchange(*done, true)) return;
				auto result = QJsonArray();
				if (const auto session = weak.get(); session && !Core::App().passcodeLocked()) {
					for (const auto peer : peers) result.push_back(Chat(*session, peer));
				}
				reply(id, result);
				if (const auto box = ref->get()) box->closeBox();
			};
			const auto choose = [=](not_null<PeerData*> peer) { complete({ peer }); };
			const auto requested = command.value(u"title"_q).toString().simplified().left(160);
			const auto title = Ovygram::Tr(u"Select chats for "_q, u"Выбор чатов для "_q) + plugin
				+ (requested.isEmpty() ? QString() : u" — "_q + requested);
			*ref = window->show(Box<PeerListBox>(
				std::make_unique<PluginPeerPicker>(owner, std::move(kinds),
					std::move(selected), multiple, choose, title),
				[=](not_null<PeerListBox*> box) {
					Ovygram::ProtectSurface(box);
					if (multiple) box->addButton(Ovygram::TrValue(u"Done"_q, u"Готово"_q), [=] {
						complete(box->collectSelectedRows());
					});
					box->addButton(Ovygram::TrValue(u"Cancel"_q, u"Отмена"_q), [=] { box->closeBox(); });
					box->boxClosing() | rpl::on_next([=] {
						if (!std::exchange(*done, true)) reply(id, QJsonArray());
					}, box->lifetime());
				}));
			return;
		}
		if (method == u"media.pick"_q) {
			const auto installation = command.value(u"installation_id"_q).toString();
			const auto name = dispatch({ { u"action"_q, u"installation_plugin_id"_q },
				{ u"installation_id"_q, installation } }).toString();
			if (name.isEmpty()) throw std::runtime_error("Unknown installation.");
			const auto pending = [=] {
				try {
					return dispatch({ { u"action"_q, u"client_pending"_q }, { u"request_id"_q, id },
						{ u"installation_id"_q, installation } }).toBool();
				} catch (const std::exception &) {
					return false;
				}
			};
			_media->pick(owner, installation, name, command, pending,
				[=](QJsonValue value) { reply(id, std::move(value)); },
				[=](QString message) { fail(id, u"FILE_ERROR"_q, message); });
			return;
		} else if (method.startsWith(u"media.local_"_q)) {
			const auto installation = command.value(u"installation_id"_q).toString();
			const auto pending = [=] {
				try {
					return dispatch({ { u"action"_q, u"client_pending"_q }, { u"request_id"_q, id },
						{ u"installation_id"_q, installation } }).toBool();
				} catch (const std::exception &) {
					return false;
				}
			};
			_media->local(owner, command, pending,
				[=](QJsonValue value) { reply(id, std::move(value)); },
				[=](QString message) { fail(id, u"MEDIA_ERROR"_q, std::move(message)); });
			return;
		} else if (method.startsWith(u"media."_q)) {
			reply(id, _media->request(owner, command));
			return;
		}
		if (method == u"rpc"_q) {
			rpc(command, owner);
			return;
		} else if (method == u"current_chat"_q) {
			const auto &windows = Core::App().windowStack();
			for (auto i = windows.rbegin(); i != windows.rend(); ++i) {
				const auto controller = (*i)->sessionController();
				if (controller && &controller->session() == owner) {
					if (const auto history = controller->activeChatCurrent().history()) {
						reply(id, Chat(*owner, history->peer));
						return;
					}
				}
			}
			reply(id, QJsonValue(QJsonValue::Null));
			return;
		} else if (method == u"get_user"_q) {
			const auto user = owner->data().userLoaded(UserId(command.value(u"user_id"_q).toString().toULongLong()));
			if (!user) {
				throw std::runtime_error("User is not loaded.");
			}
			reply(id, QJsonObject{
				{ u"account_id"_q, accountId },
				{ u"id"_q, QString::number(user->id.to<UserId>().bare) },
				{ u"first_name"_q, user->firstName },
				{ u"last_name"_q, user->lastName },
				{ u"username"_q, user->username() },
				{ u"access_hash"_q, QString::number(user->accessHash()) },
			});
			return;
		}
		const auto peer = owner->data().peerLoaded(PeerId(command.value(u"chat_id"_q).toString().toULongLong()));
		if (!peer) {
			throw std::runtime_error("Chat is not loaded.");
		}
		if (method == u"navigate"_q) {
			if (Core::App().passcodeLocked() || Ovygram::ProtectedSurfaceExists() || Ovygram::InstallationUiActive()) {
				throw std::runtime_error("Navigation is unavailable during protected UI.");
			}
			const auto windowId = command.value(u"window"_q);
			const auto widget = Ovygram::Widgets::Resolve(windowId);
			const auto &windows = Core::App().windowStack();
			for (auto i = windows.rbegin(); i != windows.rend(); ++i) {
				const auto controller = (*i)->sessionController();
				if (!controller || &controller->session() != owner
					|| (!windowId.toString().isEmpty()
						&& (!widget || (*i)->widget()->window() != widget->window()))) {
					continue;
				}
				const auto target = command.value(u"destination"_q).toString();
				const auto itemId = command.value(u"item_id"_q).toInt();
				if (target == u"chat"_q || (target == u"message"_q && itemId > 0)) {
					controller->showPeerHistory(peer, Window::SectionShow::Way::Forward,
						itemId ? MsgId(itemId) : ShowAtUnreadMsgId);
				} else if (target == u"profile"_q) {
					controller->showPeerInfo(peer);
				} else if (target == u"topic"_q && itemId > 0) {
					controller->showRepliesForMessage(owner->data().history(peer), MsgId(itemId));
				} else if (target == u"story"_q && itemId > 0) {
					controller->openPeerStory(peer, itemId, Data::StoriesContext{ Data::StoriesContextSingle() });
				} else if (target == u"stories"_q) {
					controller->openPeerStories(peer->id);
				} else if (target == u"back"_q) {
					controller->showBackFromStack();
				} else if (target == u"media"_q && itemId > 0) {
					const auto item = owner->data().message(peer, MsgId(itemId));
					const auto media = item ? item->media() : nullptr;
					if (!media) throw std::runtime_error("Message media is not loaded.");
					const auto context = Window::SessionController::MessageContext{
						.id = item->fullId(),
						.topicRootId = item->topicRootId(),
						.forceInternalViewer = true,
					};
					if (const auto photo = media->photo()) {
						controller->openPhoto(photo, context);
					} else if (const auto document = media->document()) {
						controller->openDocument(document, true, context);
					} else {
						throw std::runtime_error("Message has no photo or document.");
					}
				} else {
					throw std::runtime_error("Invalid navigation destination or ID.");
				}
				reply(id, true);
				return;
			}
			throw std::runtime_error("No matching open account window.");
		} else if (method == u"get_chat"_q) {
			reply(id, Chat(*owner, peer));
		} else if (method == u"get_message"_q) {
			const auto item = owner->data().message(peer, MsgId(command.value(u"message_id"_q).toInteger()));
			reply(id, item ? QJsonValue(Message(*owner, item)) : QJsonValue(QJsonValue::Null));
		} else {
			throw std::runtime_error("Unknown client command.");
		}
	} catch (const std::exception &error) {
		fail(id, u"SDK_ERROR"_q, QString::fromUtf8(error.what()));
	}
}

void PluginClient::rpc(const QJsonObject &command, not_null<Main::Session*> owner) {
	const auto data = Decode(command.value(u"data"_q));
	const auto id = command.value(u"id"_q).toString();
	if (_pending.contains(id)) {
		throw std::runtime_error("Request ID is already pending.");
	}
	const auto requestId = MTP::details::GetNextRequestId();
	auto request = MTP::details::SerializedRequest::Prepare(data.size() / sizeof(mtpPrime));
	const auto offset = MTP::details::SerializedRequest::kMessageBodyPosition;
	request->resize(offset + data.size() / sizeof(mtpPrime));
	memcpy(request->data() + offset, data.constData(), data.size());
	const auto dc = command.value(u"dc_id"_q).toInt(-1);
	if (dc < 0 || dc >= MTP::kDcShift) {
		throw std::runtime_error("Invalid data center.");
	}
	const auto method = mtpTypeId((*request)[offset]);
	const auto upload = (method == mtpc_upload_saveFilePart || method == mtpc_upload_saveBigFilePart);
	const auto download = (method == mtpc_upload_getFile
		|| method == mtpc_upload_getWebFile
		|| method == mtpc_upload_getCdnFile
		|| method == mtpc_upload_reuploadCdnFile
		|| method == mtpc_upload_getCdnFileHashes
		|| method == mtpc_upload_getFileHashes);
	const auto routeDc = upload
		? MTP::details::uploadDcId(dc, 0)
		: download ? MTP::downloadDcId(dc, 0) : dc;
	_pending.emplace(id, Pending{
		base::make_weak(owner.get()),
		AccountId(*owner),
		command.value(u"installation_id"_q).toString(),
		requestId,
		command.value(u"hook_stack"_q).toArray(),
	});
	const auto weak = base::make_weak(owner.get());
	const auto guard = QPointer(this);
	const auto done = [=](const MTP::Response &response) {
		if (!guard || !_pending.contains(id) || !weak) {
			return true;
		}
		_pending.erase(id);
		const auto &buffer = response.reply;
		const auto encoded = QString::fromLatin1(QByteArray(
			reinterpret_cast<const char*>(buffer.constData()),
			buffer.size() * sizeof(mtpPrime)).toBase64());
		auto updates = MTPUpdates();
		auto affected = MTPmessages_AffectedMessages();
		auto from = buffer.constData();
		const auto till = buffer.constData() + buffer.size();
		if (command.value(u"feed"_q).toString() == u"delete"_q) {
			if (affected.read(from, till) && from == till) {
				// Delete locally first: the affected pts only say that
				// the deletion is already applied.
				const auto peerId = PeerId(command.value(u"chat_id"_q).toString().toULongLong());
				auto ids = QVector<MTPint>();
				for (const auto &value : command.value(u"message_ids"_q).toArray()) {
					ids.push_back(MTP_int(value.toInteger()));
				}
				if (peerIsChannel(peerId)) {
					weak->data().processMessagesDeleted(peerId, ids);
					if (const auto peer = weak->data().peerLoaded(peerId)) {
						weak->api().applyAffectedMessages(peer, affected);
					}
				} else {
					weak->data().processNonChannelMessagesDeleted(ids);
					// Outside channels the pts are common, any such peer works.
					weak->api().applyAffectedMessages(weak->user(), affected);
				}
			}
		} else if (updates.read(from, till) && from == till) {
			weak->api().updates().applyUpdates(updates);
		} else if (!LocalHistoryRequest(data)) {
			// Scheduled messages and quick replies have their own message
			// IDs and don't belong to the chat history.
		} else {
			auto messages = MTPmessages_Messages();
			from = buffer.constData();
			if (messages.read(from, from + buffer.size()) && from == buffer.constData() + buffer.size()) {
				if (command.value(u"feed"_q).toString() == u"new"_q) {
					// A message the plugin sent itself: the short sent reply has
					// no local message to fill, so add it to the history.
					messages.match([](const MTPDmessages_messagesNotModified &) {
					}, [&](const auto &data) {
						weak->data().processUsers(data.vusers());
						weak->data().processChats(data.vchats());
						for (const auto &message : data.vmessages().v) {
							weak->data().addNewMessage(
								message,
								MessageFlags(),
								NewMessageType::Unread);
						}
					});
				} else {
					const auto peerId = PeerId(command.value(u"chat_id"_q).toString().toULongLong());
					const auto channel = peerIsChannel(peerId)
						? weak->data().channelLoaded(peerToChannel(peerId))
						: nullptr;
					weak->data().processExistingMessages(channel, messages);
				}
			}
		}
		reply(id, QJsonObject{ { u"data"_q, encoded } });
		return true;
	};
	const auto failed = [=](const MTP::Error &error, const MTP::Response &response) {
		if (guard && _pending.erase(id)) {
			fail(id, error.type(), error.description(), error.code());
		}
		return true;
	};
	owner->mtp().sendSerialized(
		requestId,
		std::move(request),
		{ done, failed },
		routeDc,
		0,
		0);
	const auto timeout = std::clamp(command.value(u"timeout"_q).toInt(60), 1, 300);
	QTimer::singleShot(timeout * 1000, this, [=] {
		if (_pending.contains(id)) {
			fail(id, u"TIMEOUT"_q, Ovygram::Tr(
				u"The request timed out."_q,
				u"Время ожидания ответа истекло."_q));
			cancel(id);
		}
	});
}

void PluginClient::cancel(const QString &id) {
	const auto found = _pending.find(id);
	if (found == _pending.end()) {
		return;
	}
	if (const auto owner = found->second.session.get()) {
		owner->mtp().cancel(found->second.requestId);
	}
	_pending.erase(found);
}

void PluginClient::emitEvent(QJsonObject event) {
	try {
		dispatch({
			{ u"action"_q, u"client_event"_q },
			{ u"event"_q, event },
		});
	} catch (const std::exception &error) {
		LOG(("Ovygram event: %1").arg(QString::fromUtf8(error.what())));
	}
}

void PluginClient::chatChanged(Main::Session &session, PeerData *peer) {
	emitEvent({
		{ u"point"_q, u"chat_changed"_q },
		{ u"account_id"_q, AccountId(session) },
		{ u"chat"_q, peer ? QJsonValue(Chat(session, peer)) : QJsonValue(QJsonValue::Null) },
	});
}

void PluginClient::notifyHookError(const QString &text) {
	LOG(("Ovygram hook: %1").arg(text));
	if (const auto window = Core::App().activeWindow()) {
		if (const auto controller = window->sessionController()) {
			controller->showToast(text);
		}
	}
}

bool PluginClient::beforeRpc(
		MTP::Instance *instance,
		mtpRequestId requestId,
		MTP::details::SerializedRequest &request,
		MTP::ResponseHandler &callbacks) {
	const auto owner = session(instance);
	const auto mask = _runtime->hookMask();
	if (!owner || !(mask & 7U)) {
		return true;
	}
	const auto accountId = AccountId(*owner);
	const auto weak = base::make_weak(owner);
	const auto reject = [&](const QString &type, const QString &message) {
		notifyHookError(message);
		// Complete after Sender and Histories have registered the request.
		// The handlers stay in MTP::Instance, so a request cancelled
		// meanwhile (its Sender destroyed, for example) gets no callback.
		QTimer::singleShot(0, this, [=] {
			if (weak) {
				auto reply = mtpBuffer();
				MTP::Error::MTPLocal(type, message).write(reply);
				weak->mtp().processCallback(
					MTP::Response{ std::move(reply), 0, requestId });
			}
		});
		return false;
	};
	const auto offset = MTP::details::SerializedRequest::kMessageBodyPosition;
	const auto data = QByteArray(
		reinterpret_cast<const char*>(request->constData() + offset),
		(*request)[MTP::details::SerializedRequest::kMessageLengthPosition]);
	auto requestData = QString::fromLatin1(data.toBase64());
	auto stack = QJsonArray();
	for (const auto &[id, pending] : _pending) {
		if (pending.requestId == requestId) {
			stack = pending.hookStack;
			break;
		}
	}
	if (mask & 3U) {
		try {
			const auto result = dispatch({
				{ u"action"_q, u"native_hook"_q },
				{ u"request"_q, QJsonObject{
					{ u"point"_q, u"before_rpc"_q },
					{ u"account_id"_q, accountId },
					{ u"request_id"_q, requestId },
					{ u"hook_stack"_q, stack },
					{ u"data"_q, requestData },
				} },
			}).toObject();
			const auto changed = Decode(result.value(u"data"_q));
			auto replacement = MTP::details::SerializedRequest::Prepare(changed.size() / sizeof(mtpPrime));
			replacement->resize(offset + changed.size() / sizeof(mtpPrime));
			memcpy(replacement->data() + offset, changed.constData(), changed.size());
			auto localTexts = std::vector<std::pair<uint64, TextWithEntities>>();
			for (const auto &entry : result.value(u"local_texts"_q).toArray()) {
				const auto object = entry.toObject();
				const auto buffer = Buffer(Decode(object.value(u"text"_q)));
				auto from = buffer.constData();
				auto text = MTPTextWithEntities();
				if (!text.read(from, from + buffer.size()) || from != buffer.constData() + buffer.size()) {
					throw std::runtime_error("Invalid modified message text.");
				}
				localTexts.emplace_back(
					uint64(object.value(u"random_id"_q).toString().toLongLong()),
					ParseTextWithEntities(owner, text));
			}
			request = std::move(replacement);
			requestData = QString::fromLatin1(changed.toBase64());
			for (auto &[randomId, text] : localTexts) {
				if (const auto item = owner->data().message(owner->data().messageIdByRandomId(randomId))) {
					// Registration keeps an existing entry, and a short sent
					// update restores the message text from that entry.
					owner->data().unregisterMessageSentData(randomId);
					owner->data().registerMessageSentData(randomId, item->history()->peer->id, text.text);
					item->setText(std::move(text));
					// setText() repaints only a message that had text before,
					// and a media message may have had no caption.
					owner->data().requestItemTextRefresh(item);
					item->history()->updateChatListEntry();
				}
			}
		} catch (const HookCancellation &error) {
			return reject(u"PLUGIN_CANCELLED"_q, QString::fromUtf8(error.what()));
		} catch (const std::exception &error) {
			return reject(u"PLUGIN_HOOK"_q, QString::fromUtf8(error.what()));
		}
	}
	if (!(mask & (1U << 2))) {
		return true;
	}
	const auto original = std::make_shared<MTP::ResponseHandler>(std::move(callbacks));
	const auto guard = QPointer(this);
	// Set once after_rpc saw the response: if the caller then fails to parse
	// it, MTP reports a parse error to fail(), which must not run it again.
	const auto handled = std::make_shared<bool>(false);
	callbacks.done = [=](const MTP::Response &response) mutable {
		if (!guard) {
			return original->done ? original->done(response) : true;
		}
		if (!weak) {
			return true;
		}
		*handled = true;
		auto changed = response;
		auto error = std::optional<MTP::Error>();
		if (!afterRpc(accountId, requestId, requestData, stack, changed, error) && !error) {
			error = MTP::Error::Local(u"PLUGIN_HOOK"_q, Ovygram::Tr(
				u"Plugin failed to handle the response."_q,
				u"Ошибка обработки ответа плагином."_q));
		}
		if (error) {
			if (original->fail) {
				original->fail(*error, changed);
			}
			// Already dispatched to original->fail; returning false would make
			// MTP emit a bogus second fail(RESPONSE_PARSE_FAILED).
			return true;
		}
		return original->done ? original->done(changed) : true;
	};
	callbacks.fail = [=](
			const MTP::Error &error,
			const MTP::Response &response) {
		// A temporary error (flood wait, server error) is usually retried by
		// MTP, and after_rpc sees the final result instead.
		if (!guard || *handled || MTP::IsTemporaryError(error)) {
			return original->fail ? original->fail(error, response) : false;
		}
		if (!weak) {
			return true;
		}
		*handled = true;
		auto changed = response;
		auto changedError = std::optional<MTP::Error>(error);
		if (!afterRpc(accountId, requestId, requestData, stack, changed, changedError) && !changedError) {
			changedError = MTP::Error::Local(u"PLUGIN_HOOK"_q, Ovygram::Tr(
				u"Plugin failed to handle the response."_q,
				u"Ошибка обработки ответа плагином."_q));
		}
		if (changedError) {
			return original->fail ? original->fail(*changedError, changed) : false;
		}
		return original->done ? original->done(changed) : true;
	};
	return true;
}

bool IsPluginRpcCancelled(const MTP::Error &error) {
	return error.code() == 0 && error.type() == u"CLIENT_PLUGIN_CANCELLED"_q;
}

bool PluginClient::afterRpc(
		const QString &accountId,
		mtpRequestId requestId,
		const QString &requestData,
		const QJsonArray &hookStack,
		MTP::Response &response,
		std::optional<MTP::Error> &error) {
	if (!(_runtime->hookMask() & (1U << 2))) {
		return true;
	}
	try {
		const auto encoded = QString::fromLatin1(QByteArray(
			reinterpret_cast<const char*>(response.reply.constData()),
			response.reply.size() * sizeof(mtpPrime)).toBase64());
		const auto result = dispatch({
			{ u"action"_q, u"native_hook"_q },
			{ u"request"_q, QJsonObject{
				{ u"point"_q, u"after_rpc"_q },
				{ u"account_id"_q, accountId },
				{ u"request_id"_q, requestId },
				{ u"request_data"_q, requestData },
				{ u"hook_stack"_q, hookStack },
				{ u"data"_q, error ? QString() : encoded },
				{ u"error"_q, error ? QJsonValue(RpcError(*error)) : QJsonValue(QJsonValue::Null) },
			} },
		}).toObject();
		if (result.value(u"error"_q).isObject()) {
			const auto changed = result.value(u"error"_q).toObject();
			auto code = changed.value(u"code"_q).toInt();
			auto name = changed.value(u"name"_q).toString();
			if (code < 0 || code >= 500) {
				// MTP would resend the request for these codes.
				code = 400;
			}
			if (MTP::IsFloodError(name)) {
				name = u"PLUGIN_"_q + name;
			}
			error = MTP::Error(MTP_rpc_error(
				MTP_int(code),
				MTP_bytes((name
					+ u": "_q + changed.value(u"description"_q).toString()).toUtf8())));
		} else {
			response.reply = Buffer(Decode(result.value(u"data"_q)));
			error.reset();
		}
		return true;
	} catch (const HookCancellation &failure) {
		const auto text = QString::fromUtf8(failure.what());
		notifyHookError(text);
		error = MTP::Error::Local(u"PLUGIN_CANCELLED"_q, text);
		return false;
	} catch (const std::exception &failure) {
		// A broken hook must not break Telegram: keep the server answer.
		notifyHookError(QString::fromUtf8(failure.what()));
		return true;
	}
}

bool PluginClient::beforeUpdates(Main::Session &session, MTPUpdates &updates) {
	if (!(_runtime->hookMask() & (1U << 3))) {
		return true;
	}
	try {
		const auto result = dispatch({
			{ u"action"_q, u"native_hook"_q },
			{ u"request"_q, QJsonObject{
				{ u"point"_q, u"before_updates"_q },
				{ u"account_id"_q, AccountId(session) },
				{ u"data"_q, Encode(updates) },
			} },
		}).toObject();
		const auto buffer = Buffer(Decode(result.value(u"data"_q)));
		auto from = buffer.constData();
		auto changed = MTPUpdates();
		if (!changed.read(from, from + buffer.size()) || from != buffer.constData() + buffer.size()) {
			throw std::runtime_error("Invalid modified Updates.");
		}
		updates = std::move(changed);
		return true;
	} catch (const HookCancellation &error) {
		// The hook asked to skip these updates.
		notifyHookError(QString::fromUtf8(error.what()));
		return false;
	} catch (const std::exception &error) {
		// A broken hook must not lose server updates: apply them unchanged.
		notifyHookError(QString::fromUtf8(error.what()));
		return true;
	}
}

void PluginClient::observeMessages(
		Main::Session &session,
		const MTPVector<MTPMessage> &messages) {
	if (!(_runtime->hookMask() & (1U << 4))) {
		return;
	}
	for (const auto &message : messages.v) {
		emitEvent({
			{ u"point"_q, u"raw_message"_q },
			{ u"account_id"_q, AccountId(session) },
			{ u"data"_q, Encode(message) },
		});
	}
}

void PluginClient::observeSentMessage(
		Main::Session &session,
		not_null<HistoryItem*> item) {
	if (_runtime->hookMask() & (1U << 4)) {
		emitEvent({
			{ u"point"_q, u"new_message"_q },
			{ u"account_id"_q, AccountId(session) },
			{ u"message"_q, Message(session, item) },
		});
	}
}

void PluginClient::observeUpdate(Main::Session &session, const MTPUpdate &update) {
	const auto mask = _runtime->hookMask();
	if (!mask) return;
	const auto has = [&](PluginEventBit bit) {
		return (mask & (1U << static_cast<unsigned>(bit))) != 0;
	};
	switch (update.type()) {
	case mtpc_updateMessageReactions:
		if (!has(PluginEventBit::Reaction)) return;
		break;
	case mtpc_updateEditForumTopic:
	case mtpc_updatePinnedForumTopic:
	case mtpc_updatePinnedForumTopics:
		if (!has(PluginEventBit::Topic)) return;
		break;
	case mtpc_updateReadHistoryInbox:
	case mtpc_updateReadHistoryOutbox:
	case mtpc_updateReadChannelInbox:
	case mtpc_updateReadChannelOutbox:
	case mtpc_updateReadMessagesContents:
	case mtpc_updateChannelReadMessagesContents:
	case mtpc_updateReadChannelDiscussionInbox:
	case mtpc_updateReadChannelDiscussionOutbox:
	case mtpc_updateReadMonoForumInbox:
	case mtpc_updateReadMonoForumOutbox:
		if (!has(PluginEventBit::Read)) return;
		break;
	case mtpc_updateNewMessage:
	case mtpc_updateNewChannelMessage:
	case mtpc_updateEditMessage:
	case mtpc_updateEditChannelMessage:
	case mtpc_updateDeleteMessages:
	case mtpc_updateDeleteChannelMessages:
		if (!(mask & ((1U << 4) | (1U << 5) | (1U << 6))) && !has(PluginEventBit::Topic)) return;
		break;
	default:
		return;
	}
	emitEvent({
		{ u"point"_q, u"raw_update"_q },
		{ u"account_id"_q, AccountId(session) },
		{ u"data"_q, Encode(update) },
	});
}

void PluginClient::observeUpdates(Main::Session &session, const MTPUpdates &updates) {
	if (!(_runtime->hookMask() & (1U << 4))
		|| (updates.type() != mtpc_updateShortMessage && updates.type() != mtpc_updateShortChatMessage)) {
		return;
	}
	emitEvent({
		{ u"point"_q, u"raw_updates"_q },
		{ u"account_id"_q, AccountId(session) },
		{ u"data"_q, Encode(updates) },
	});
}

bool PluginBeforeRpc(
		MTP::Instance *instance,
		mtpRequestId requestId,
		MTP::details::SerializedRequest &request,
		MTP::ResponseHandler &callbacks) {
	const auto client = Core::App().pluginClient();
	return !client || QThread::currentThread() != client->thread()
		|| client->beforeRpc(instance, requestId, request, callbacks);
}

bool PluginBeforeUpdates(Main::Session &session, MTPUpdates &updates) {
	const auto client = Core::App().pluginClient();
	return !client || client->beforeUpdates(session, updates);
}

void PluginObserveUpdate(Main::Session &session, const MTPUpdate &update) {
	if (const auto client = Core::App().pluginClient()) {
		client->observeUpdate(session, update);
	}
}

void PluginObserveUpdates(Main::Session &session, const MTPUpdates &updates) {
	if (const auto client = Core::App().pluginClient()) {
		client->observeUpdates(session, updates);
	}
}

void PluginObserveMessages(
		Main::Session &session,
		const MTPVector<MTPMessage> &messages) {
	if (const auto client = Core::App().pluginClient()) {
		client->observeMessages(session, messages);
	}
}

void PluginObserveSentMessage(
		Main::Session &session,
		not_null<HistoryItem*> item) {
	if (const auto client = Core::App().pluginClient()) {
		client->observeSentMessage(session, item);
	}
}

bool PluginClient::observes(PluginEventBit bit) const {
	return (_runtime->hookMask() & (1U << static_cast<unsigned>(bit))) != 0;
}

void PluginClient::postLocalEvent(PluginEventBit bit, QJsonObject event) {
	// Don't enter the plugin host reentrantly during selection/layout or while
	// DownloadManager still owns iterators into a mutating queue.
	crl::on_main(this, [=] {
		if (bit == PluginEventBit::SearchText && Ovygram::ProtectedSurfaceExists()) {
			return;
		}
		if (bit == PluginEventBit::Selection
			&& (Core::App().passcodeLocked()
				|| !Ovygram::Widgets::Resolve(event.value(u"details"_q).toObject().value(u"window"_q)))) {
			return;
		}
		if ((bit == PluginEventBit::Interface || bit == PluginEventBit::LinkOpened
				|| bit == PluginEventBit::SearchText)
			&& (Core::App().passcodeLocked() || Core::App().screenIsLocked())) {
			return;
		}
		const auto account = event.value(u"account_id"_q).toString();
		if (observes(bit) && (account.isEmpty() || session(account))) emitEvent(event);
	});
}

Ovygram::ClientActionDecision PluginClient::clientAction(QJsonObject request) {
	if (!observes(PluginEventBit::ClientAction)
		|| Core::App().passcodeLocked()
		|| Core::App().screenIsLocked()
		|| Ovygram::InstallationUiActive()
		|| Ovygram::ProtectedSurfaceExists()
		|| !QCoreApplication::instance()
		|| QThread::currentThread() != QCoreApplication::instance()->thread()) {
		return {};
	}
	try {
		const auto result = dispatch({
			{ u"action"_q, u"client_action"_q },
			{ u"request"_q, std::move(request) },
		}).toObject();
		const auto text = result.value(u"text"_q);
		return {
			.cancelled = result.value(u"cancelled"_q).toBool(),
			.text = text.isString() ? std::optional<QString>(text.toString()) : std::nullopt,
			.installationId = result.value(u"installation_id"_q).toString(),
		};
	} catch (const HookCancellation &) {
		return { .cancelled = true };
	} catch (const std::exception &error) {
		LOG(("Ovygram client action: %1").arg(QString::fromUtf8(error.what())));
		return {};
	}
}

bool PluginClient::beforeOpenAttachment(not_null<HistoryItem*> item, const QString &path) {
	const auto peer = item->history()->peer;
	if (!observes(PluginEventBit::ClientAction) || item->forbidsForward() || item->isEphemeral()) {
		return false;
	}
	const auto file = QFileInfo(path);
	const auto token = QUuid::createUuid().toString(QUuid::WithoutBraces);
	const auto decision = clientAction({
		{ u"action"_q, u"open_attachment"_q },
		{ u"account_id"_q, AccountId(peer->session()) },
		{ u"chat_id"_q, QString::number(peer->id.value) },
		{ u"message_id"_q, qint64(item->id.bare) },
		{ u"details"_q, QJsonObject{
			{ u"name"_q, file.fileName() }, { u"extension"_q, file.suffix().toLower() },
			{ u"copy_token"_q, token },
		} },
	});
	if (decision.cancelled && !decision.installationId.isEmpty()) {
		_media->shareOpenedAttachment(&peer->session(), decision.installationId, token, path);
	}
	return decision.cancelled;
}

void PluginSelectionChanged(History &history, QWidget *window, const MessageIdsList &ids) {
	const auto client = Core::App().pluginClient();
	if (!client || !window || !window->window()
		|| !client->observes(PluginEventBit::Selection)
		|| Core::App().passcodeLocked()) {
		return;
	}
	const auto handle = Ovygram::Widgets::HandleFor(window->window());
	if (handle.isEmpty()) return;
	auto rows = QJsonArray();
	auto localIds = QJsonArray();
	for (const auto &id : ids) {
		rows.push_back(QJsonObject{
			{ u"chat_id"_q, QString::number(id.peer.value) },
			{ u"message_id"_q, id.msg.bare },
		});
		if (id.peer == history.peer->id) localIds.push_back(id.msg.bare);
	}
	client->postLocalEvent(PluginEventBit::Selection, {
		{ u"point"_q, u"selection_changed"_q }, { u"account_id"_q, AccountId(history.session()) },
		{ u"chat_id"_q, QString::number(history.peer->id.value) }, { u"message_ids"_q, localIds },
		{ u"details"_q, QJsonObject{ { u"items"_q, rows },
			{ u"window"_q, handle } } },
	});
}

void PluginDownloadEvent(not_null<HistoryItem*> item, bool finished, qint64 size) {
	const auto client = Core::App().pluginClient();
	const auto bit = finished ? PluginEventBit::DownloadFinished : PluginEventBit::DownloadStarted;
	if (!client || !client->observes(bit)) return;
	client->postLocalEvent(bit, {
		{ u"point"_q, finished ? u"download_finished"_q : u"download_started"_q },
		{ u"account_id"_q, AccountId(item->history()->session()) },
		{ u"chat_id"_q, QString::number(item->history()->peer->id.value) },
		{ u"message_ids"_q, QJsonArray{ item->id.bare } },
		{ u"details"_q, QJsonObject{ { u"size"_q, size } } },
	});
}

void PluginChatChanged(Main::Session &session, PeerData *peer) {
	if (const auto client = Core::App().pluginClient()) {
		client->chatChanged(session, peer);
	}
}

} // namespace Api

namespace Ovygram {
namespace {

QString EventAccount(PeerData *peer) {
	return peer ? QString::number(peer->session().uniqueId()) : QString();
}

} // namespace

bool HasPluginClientActions() {
	const auto client = Core::App().pluginClient();
	return client && client->observes(Api::PluginEventBit::ClientAction);
}

ClientActionDecision BeforeClientAction(
		const QString &action,
		PeerData *peer,
		HistoryItem *item,
		std::optional<QString> text,
		QJsonObject details) {
	const auto client = Core::App().pluginClient();
	if (!client || !client->observes(Api::PluginEventBit::ClientAction)) {
		return {};
	}
	if (item) {
		peer = item->history()->peer;
	}
	auto request = QJsonObject{
		{ u"action"_q, action },
		{ u"account_id"_q, EventAccount(peer) },
		{ u"details"_q, std::move(details) },
	};
	if (peer) request.insert(u"chat_id"_q, QString::number(peer->id.value));
	if (item) request.insert(u"message_id"_q, qint64(item->id.bare));
	if (text) request.insert(u"text"_q, text->left(32768));
	return client->clientAction(std::move(request));
}

bool BeforePluginOpenAttachment(HistoryItem *item, const QString &path) {
	const auto client = Core::App().pluginClient();
	return item && client && client->beforeOpenAttachment(item, path);
}

void PluginInterfaceEvent(const QString &name, PeerData *peer, QJsonObject details) {
	if (const auto client = Core::App().pluginClient();
			client && client->observes(Api::PluginEventBit::Interface)) {
		details.insert(u"name"_q, name);
		auto event = QJsonObject{
			{ u"point"_q, u"interface_event"_q },
			{ u"account_id"_q, EventAccount(peer) },
			{ u"details"_q, std::move(details) },
		};
		if (peer) event.insert(u"chat_id"_q, QString::number(peer->id.value));
		client->postLocalEvent(Api::PluginEventBit::Interface, std::move(event));
	}
}

void PluginLinkOpened(const QString &url, bool handled, PeerData *peer) {
	if (const auto client = Core::App().pluginClient();
			client && client->observes(Api::PluginEventBit::LinkOpened)) {
		client->postLocalEvent(Api::PluginEventBit::LinkOpened, {
			{ u"point"_q, u"link_opened"_q },
			{ u"account_id"_q, EventAccount(peer) },
			{ u"details"_q, QJsonObject{ { u"url"_q, url }, { u"handled"_q, handled } } },
		});
	}
}

} // namespace Ovygram
