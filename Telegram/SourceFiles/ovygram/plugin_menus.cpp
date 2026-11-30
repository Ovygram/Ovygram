#include "ovygram/plugin_menus.h"

#include "base/weak_ptr.h"
#include "core/application.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "history/history.h"
#include "history/history_item.h"
#include "main/main_session.h"
#include "ovygram/i18n.h"
#include "ovygram/plugin_install.h"
#include "ovygram/plugin_main_menu.h"
#include "ovygram/plugin_popup_menu.h"
#include "ovygram/plugin_widgets.h"
#include "ui/widgets/menu/menu_add_action_callback.h"
#include "ui/widgets/popup_menu.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"
#include "styles/style_menu_icons.h"

#include <QtCore/QJsonArray>

#include <map>
#include <set>
#include <stdexcept>
#include <vector>

namespace Ovygram {
namespace {

constexpr auto kMaximumText = 64;
constexpr auto kMaximumItems = 64;

enum class Location {
	Main,
	Chat,
	Profile,
	Message,
};

struct Item {
	QString installationId;
	Location location = Location::Main;
	QString text;
	std::set<QString> kinds; // Chat kinds, empty for all.
	bool informational = false;
	QString target;
	PluginPopupMenuAnchor anchor;
	bool hide = false;
	bool replace = false;
};

struct State {
	std::map<QString, Item> items; // Rule ID -> item, ordered by ID.
	std::vector<QString> order; // Rule IDs in the order of adding.
	std::function<void(QJsonObject)> send;
	Menus::Describer describe;
};

State &Get() {
	static auto result = State();
	return result;
}

[[nodiscard]] QString ChatKind(not_null<PeerData*> peer) {
	return peerIsChannel(peer->id)
		? u"channel"_q
		: peerIsChat(peer->id)
		? u"chat"_q
		: u"user"_q;
}

// Items of the location, in the order plugins added them.
[[nodiscard]] std::vector<std::pair<QString, Item>> ItemsFor(
		Location location,
		PeerData *peer) {
	auto result = std::vector<std::pair<QString, Item>>();
	const auto &state = Get();
	for (const auto &id : state.order) {
		const auto i = state.items.find(id);
		if (i == end(state.items) || i->second.location != location) {
			continue;
		} else if (!i->second.kinds.empty()
			&& (!peer || !i->second.kinds.contains(ChatKind(peer)))) {
			continue;
		}
		result.emplace_back(*i);
	}
	return result;
}

void Clicked(
		const QString &ruleId,
		Main::Session *session,
		PeerData *peer,
		HistoryItem *item,
		QJsonObject value = {}) {
	if (InstallationUiActive() || Core::App().passcodeLocked()) {
		return;
	}
	const auto &state = Get();
	const auto i = state.items.find(ruleId);
	if (i == end(state.items) || !state.send) {
		return;
	}
	if (session) {
		const auto described = Menus::DescribeContext(*session, peer, item);
		for (auto i = described.constBegin(); i != described.constEnd(); ++i) {
			value.insert(i.key(), i.value());
		}
	}
	state.send(QJsonObject{
		{ u"installation_id"_q, i->second.installationId },
		{ u"type"_q, u"menu_click"_q },
		{ u"rule_id"_q, ruleId },
		{ u"value"_q, value },
	});
}

[[nodiscard]] Location ParseLocation(const QString &value) {
	if (value == u"main"_q) {
		return Location::Main;
	} else if (value == u"chat"_q) {
		return Location::Chat;
	} else if (value == u"message"_q) {
		return Location::Message;
	} else if (value == u"profile"_q) {
		return Location::Profile;
	}
	throw std::runtime_error("Menu must be main, chat, profile or message.");
}

[[nodiscard]] bool IsMessageAction(const QString &value) {
	return value == u"reply"_q
		|| value == u"copy_text"_q
		|| value == u"copy_link"_q
		|| value == u"forward"_q
		|| value == u"edit"_q
		|| value == u"pin"_q;
}

} // namespace

void FillMainMenu(
		not_null<Ui::VerticalLayout*> menu,
		not_null<Window::SessionController*> controller) {
	const auto weak = base::make_weak(controller);
	auto actions = std::vector<PluginMainMenuAction>();
	for (const auto &[id, item] : ItemsFor(Location::Main, nullptr)) {
		actions.push_back({
			.text = item.text,
			.activate = [weak, ruleId = id] {
				if (const auto strong = weak.get()) {
					const auto session = &strong->session();
					strong->window().hideSettingsAndLayer();
					Clicked(ruleId, session, nullptr, nullptr);
				}
			},
		});
	}
	AddPluginMainMenuGroup(menu, std::move(actions));
}

void FillPeerMenu(Location location, PeerData *peer, const Ui::Menu::MenuCallback &addAction) {
	if (!peer) {
		return;
	}
	const auto session = base::make_weak(&peer->session());
	const auto peerId = peer->id;
	for (const auto &[id, item] : ItemsFor(location, peer)) {
		const auto ruleId = id;
		addAction(item.text, [=] {
			if (const auto strong = session.get()) {
				Clicked(
					ruleId,
					strong,
					strong->data().peerLoaded(peerId),
					nullptr);
			}
		}, &st::menuIconCustomize);
	}
}

void FillChatMenu(PeerData *peer, const Ui::Menu::MenuCallback &addAction) {
	FillPeerMenu(Location::Chat, peer, addAction);
}

void FillProfileMenu(PeerData *peer, const Ui::Menu::MenuCallback &addAction) {
	FillPeerMenu(Location::Profile, peer, addAction);
}

void FillMessageMenu(
		not_null<Ui::PopupMenu*> menu,
		not_null<QWidget*> source,
		HistoryItem *item,
		MessageMenuContext context) {
	if (!item) {
		return;
	}
	const auto items = ItemsFor(Location::Message, item->history()->peer);
	if (items.empty()) {
		return;
	}
	const auto session = base::make_weak(&item->history()->session());
	const auto itemId = item->fullId();
	auto selected = QJsonArray();
	for (const auto &id : context.selected) {
		selected.push_back(QJsonObject{
			{ u"chat_id"_q, QString::number(id.peer.value) },
			{ u"message_id"_q, id.msg.bare },
		});
	}
	const auto target = QJsonObject{
		{ u"window"_q, Widgets::HandleFor(source->window()) },
		{ u"topic_id"_q, item->topicRootId().bare },
		{ u"selected_messages"_q, std::move(selected) },
		{ u"selected_text"_q, std::move(context.selectedText) },
	};
	auto rows = std::vector<PluginPopupMenuRow>();
	auto edits = std::vector<PluginPopupMenuEdit>();
	rows.reserve(items.size());
	for (const auto &[id, entry] : items) {
		auto activate = Fn<void()>();
		if (!entry.informational && (entry.target.isEmpty() || entry.replace)) {
			activate = [=, ruleId = id] {
				if (const auto strong = session.get()) {
					if (const auto found = strong->data().message(itemId)) {
						Clicked(ruleId, strong, found->history()->peer, found, target);
					}
				}
			};
		}
		if (entry.target.isEmpty()) {
			rows.push_back({ entry.text, std::move(activate), entry.anchor });
		} else {
			edits.push_back({ entry.target, entry.text, std::move(activate), entry.anchor, entry.hide });
		}
	}
	ApplyPluginPopupMenuRules(menu, std::move(rows), std::move(edits));
}

namespace Menus {

void SetEventSender(std::function<void(QJsonObject)> send) {
	Get().send = std::move(send);
}

void SetDescriber(Describer describer) {
	Get().describe = std::move(describer);
}

QJsonObject DescribeContext(Main::Session &session, PeerData *peer, HistoryItem *item) {
	auto result = Get().describe ? Get().describe(session, peer, item) : QJsonObject();
	result.insert(u"account_id"_q, QString::number(session.uniqueId()));
	return result;
}

void Handle(const QJsonObject &command) {
	const auto method = command.value(u"method"_q).toString();
	const auto installationId = command.value(u"installation_id"_q).toString();
	const auto ruleId = command.value(u"rule_id"_q).toString();
	if (ruleId.isEmpty()) {
		throw std::runtime_error("A menu item needs an ID.");
	}
	auto &state = Get();
	if (const auto i = state.items.find(ruleId);
		i != end(state.items) && i->second.installationId != installationId) {
		throw std::runtime_error("Menu item belongs to another installation.");
	}
	if (method == u"ui.menu.add"_q) {
		auto item = Item{
			.installationId = installationId,
			.location = ParseLocation(command.value(u"menu"_q).toString()),
			.text = command.value(u"text"_q).toString().trimmed(),
			.informational = command.value(u"informational"_q).toBool(),
			.target = command.value(u"target"_q).toString(),
			.anchor = { command.value(u"anchor"_q).toString(), command.value(u"after"_q).toBool() },
			.hide = command.value(u"hide"_q).toBool(),
			.replace = command.value(u"replace"_q).toBool(),
		};
		if (item.informational && item.location != Location::Message) {
			throw std::runtime_error(Tr(
				u"Informational rows require a message menu."_q,
				u"Информационные строки доступны в меню сообщения."_q).toStdString());
		}
		const auto anchored = !item.anchor.action.isEmpty();
		const auto editing = !item.target.isEmpty();
		const auto changes = anchored || !item.text.isEmpty() || item.replace;
		if (((anchored || editing) && item.location != Location::Message)
			|| (anchored && !IsMessageAction(item.anchor.action))
			|| (editing && (!IsMessageAction(item.target) || item.informational
				|| (item.target == item.anchor.action) || (item.hide == changes)))
			|| (!editing && (item.hide || item.replace))) {
			throw std::runtime_error(Tr(
				u"Invalid native menu rule."_q,
				u"Некорректное правило штатного меню."_q).toStdString());
		}
		if ((!editing && item.text.isEmpty()) || item.text.size() > kMaximumText) {
			throw std::runtime_error("Menu item text must have 1 to 64 characters.");
		}
		for (const auto &kind : command.value(u"kinds"_q).toArray()) {
			const auto value = kind.toString();
			if (value != u"user"_q && value != u"chat"_q && value != u"channel"_q) {
				throw std::runtime_error("Chat kinds are user, chat and channel.");
			}
			item.kinds.insert(value);
		}
		if (!state.items.contains(ruleId)) {
			if (state.items.size() >= kMaximumItems) {
				throw std::runtime_error("Too many plugin menu items.");
			}
			state.order.push_back(ruleId);
		}
		state.items[ruleId] = std::move(item);
	} else if (method == u"ui.menu.remove"_q) {
		state.items.erase(ruleId);
		std::erase(state.order, ruleId);
	} else {
		throw std::runtime_error("Unknown menu command.");
	}
}

void RemovePlugin(const QString &installationId) {
	auto &state = Get();
	std::erase_if(state.items, [&](const auto &entry) {
		return entry.second.installationId == installationId;
	});
	std::erase_if(state.order, [&](const QString &id) {
		return !state.items.contains(id);
	});
}

} // namespace Menus
} // namespace Ovygram
