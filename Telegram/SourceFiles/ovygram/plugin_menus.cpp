#include "ovygram/plugin_menus.h"

#include "base/weak_ptr.h"
#include "api/api_text_entities.h"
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
#include "ovygram/protected_ui.h"
#include "ui/widgets/menu/menu_add_action_callback.h"
#include "ui/widgets/popup_menu.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"
#include "styles/style_menu_icons.h"

#include <QtCore/QJsonArray>
#include <QtCore/QPointer>
#include <QtCore/QStringList>
#include <QtCore/QTimer>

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
	Send,
};

struct Item {
	QString installationId;
	Location location = Location::Main;
	QString text;
	std::set<QString> kinds; // Chat kinds, empty for all.
	bool informational = false;
	QString target;
	QString when;
	PluginPopupMenuAnchor anchor;
	bool hide = false;
	bool replace = false;
	bool dynamic = false;
	bool provider = false;
	QStringList submenu;
};

struct PendingInfo {
	QString rule;
	QPointer<Ui::PopupMenu> menu;
	QPointer<Ui::Menu::ItemBase> row;
};

struct State {
	std::map<QString, Item> items; // Rule ID -> item, ordered by ID.
	std::vector<QString> order; // Rule IDs in the order of adding.
	std::function<void(QJsonObject)> send;
	Menus::Describer describe;
	Menus::Opener open;
	std::map<QString, PendingInfo> pending;
	quint64 nextInfo = 0;
	quint64 nextMenu = 0;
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
		QJsonObject value = {},
		const QString &type = u"menu_click"_q) {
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
		{ u"type"_q, type },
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
	} else if (value == u"send"_q) {
		return Location::Send;
	} else if (value == u"profile"_q) {
		return Location::Profile;
	}
	throw std::runtime_error("Unknown menu.");
}

[[nodiscard]] QString LocationName(Location location) {
	switch (location) {
	case Location::Main: return u"main"_q;
	case Location::Chat: return u"chat"_q;
	case Location::Profile: return u"profile"_q;
	case Location::Message: return u"message"_q;
	case Location::Send: return u"send"_q;
	}
	return QString();
}

[[nodiscard]] bool IsMenuAction(Location location, const QString &value) {
	if (location == Location::Send) {
		return value == u"silent"_q || value == u"schedule"_q
			|| value == u"when_online"_q;
	}
	if (location == Location::Chat) {
		return value == u"open_profile"_q || value == u"pin"_q || value == u"edit_contact"_q;
	}
	if (location == Location::Profile) return value == u"edit_contact"_q;
	if (location != Location::Message) return false;
	return value == u"reply"_q
		|| value == u"copy_text"_q
		|| value == u"copy_link"_q
		|| value == u"forward"_q
		|| value == u"edit"_q
		|| value == u"pin"_q
		|| value == u"select"_q
		|| value == u"send_to_saved"_q;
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
		if (item.informational || !item.target.isEmpty() || !item.submenu.isEmpty() || item.provider) continue;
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

static void FillPopup(
		not_null<Ui::PopupMenu*> menu,
		not_null<QWidget*> source,
		PeerData *peer,
		HistoryItem *item,
		Location location,
		qint64 topicId,
		MessageMenuContext context) {
	if (!peer) {
		return;
	}
	const auto items = ItemsFor(location, peer);
	if (items.empty()) {
		return;
	}
	const auto session = base::make_weak(&peer->session());
	const auto peerId = peer->id;
	const auto itemId = item ? item->fullId() : FullMsgId();
	auto selected = QJsonArray();
	for (const auto &id : context.selected) {
		selected.push_back(QJsonObject{
			{ u"chat_id"_q, QString::number(id.peer.value) },
			{ u"message_id"_q, id.msg.bare },
		});
	}
	auto rich = QString();
	if (!context.selectedText.entities.empty()) {
		auto data = mtpBuffer();
		MTP_textWithEntities(MTP_string(context.selectedText.text),
			Api::EntitiesToMTP(&peer->session(), context.selectedText.entities)).write(data);
		rich = QString::fromLatin1(QByteArray(
			reinterpret_cast<const char*>(data.constData()),
			data.size() * sizeof(mtpPrime)).toBase64());
	}
	const auto target = QJsonObject{
		{ u"window"_q, Widgets::HandleFor(source->window()) },
		{ u"topic_id"_q, topicId },
		{ u"selected_messages"_q, std::move(selected) },
		{ u"selected_text"_q, context.selectedText.text },
		{ u"selected_rich_text"_q, rich },
	};
	auto providerRules = QJsonArray();
	for (const auto &[id, entry] : items) {
		if (entry.provider && MatchesPluginMessageMenuSelection(entry.when,
				!context.selectedText.text.isEmpty(), !context.selected.empty())) {
			providerRules.push_back(id);
		}
	}
	auto menuId = QString();
	auto dynamicEntries = QJsonObject();
	if (!providerRules.isEmpty() && Get().open && !InstallationUiActive()
		&& !Core::App().passcodeLocked() && !Core::App().screenIsLocked()
		&& !ProtectedSurfaceExists()) {
		menuId = QString::number(++Get().nextMenu);
		auto openValue = target;
		const auto described = Menus::DescribeContext(peer->session(), peer, item);
		for (auto i = described.constBegin(); i != described.constEnd(); ++i) {
			openValue.insert(i.key(), i.value());
		}
		const auto reply = Get().open(QJsonObject{
			{ u"menu"_q, LocationName(location) },
			{ u"menu_id"_q, menuId },
			{ u"rules"_q, std::move(providerRules) },
			{ u"value"_q, std::move(openValue) },
		});
		dynamicEntries = reply.value(u"entries"_q).toObject();
	}
	auto rows = std::vector<PluginPopupMenuRow>();
	auto edits = std::vector<PluginPopupMenuEdit>();
	auto totalDynamic = 0;
	rows.reserve(items.size());
	for (const auto &[id, entry] : items) {
		if (!MatchesPluginMessageMenuSelection(entry.when,
				!context.selectedText.text.isEmpty(), !context.selected.empty())) {
			continue;
		}
		const auto run = [session, peerId, itemId, ruleId = id](
				QJsonObject value,
				QString type = u"menu_click"_q) {
			if (const auto strong = session.get()) {
				const auto found = itemId ? strong->data().message(itemId) : nullptr;
				const auto loaded = strong->data().peerLoaded(peerId);
				if (loaded && (!itemId || found)) Clicked(ruleId, strong, loaded, found, std::move(value), type);
			}
		};
		if (entry.provider) {
			const auto list = dynamicEntries.value(id).toArray();
			for (const auto &rawValue : list) {
				if (totalDynamic >= kMaximumItems) {
					break;
				}
				const auto spec = rawValue.toObject();
				const auto text = spec.value(u"text"_q).toString().trimmed();
				const auto informational = spec.value(u"informational"_q).toBool();
				const auto editTarget = spec.value(u"target"_q).toString();
				const auto anchor = PluginPopupMenuAnchor{
					spec.value(u"anchor"_q).toString(),
					spec.value(u"after"_q).toBool(),
				};
				const auto hide = spec.value(u"hide"_q).toBool();
				const auto replace = spec.value(u"replace"_q).toBool();
				const auto actionId = spec.value(u"action_id"_q).toString();
				const auto anchored = !anchor.action.isEmpty();
				const auto editing = !editTarget.isEmpty();
				const auto changes = anchored || !text.isEmpty() || replace;
				if ((anchored && !IsMenuAction(location, anchor.action))
					|| (editing && (!IsMenuAction(location, editTarget) || informational
						|| (editTarget == anchor.action) || (hide == changes)))
					|| (!editing && (hide || replace))
					|| ((!editing && text.isEmpty()) || text.size() > kMaximumText)) {
					continue;
				}
				auto submenuLabels = QStringList();
				const auto rawSubmenu = spec.value(u"submenu"_q).toArray();
				if (!rawSubmenu.isEmpty()) {
					if (rawSubmenu.size() > 16 || editing || informational || actionId.isEmpty()) {
						continue;
					}
					auto validSubmenu = true;
					for (const auto &labelValue : rawSubmenu) {
						const auto label = labelValue.toString().trimmed();
						if (label.isEmpty() || label.size() > kMaximumText) {
							validSubmenu = false;
							break;
						}
						submenuLabels.push_back(label);
					}
					if (!validSubmenu) {
						continue;
					}
				}
				if ((!editing && !informational && submenuLabels.isEmpty() && actionId.isEmpty())
					|| (replace && actionId.isEmpty())) {
					continue;
				}
				++totalDynamic;
				auto activate = Fn<void()>();
				if (!informational && submenuLabels.isEmpty() && (!editing || replace)) {
					activate = [target, menuId, actionId, run] {
						auto value = target;
						value.insert(u"menu_id"_q, menuId);
						value.insert(u"action_id"_q, actionId);
						run(std::move(value), u"menu_dynamic_click"_q);
					};
				}
				if (!editing) {
					auto row = PluginPopupMenuRow{ text, std::move(activate), anchor };
					for (auto i = 0; i < submenuLabels.size(); ++i) {
						row.submenu.emplace_back(submenuLabels[i], [target, menuId, actionId, i, run] {
							auto value = target;
							value.insert(u"menu_id"_q, menuId);
							value.insert(u"action_id"_q, actionId);
							value.insert(u"submenu_index"_q, i);
							run(std::move(value), u"menu_dynamic_click"_q);
						});
					}
					rows.push_back(std::move(row));
				} else {
					edits.push_back({ editTarget, text, std::move(activate), anchor, hide });
				}
			}
			continue;
		}
		auto activate = Fn<void()>();
		if (!entry.informational && entry.submenu.isEmpty() && (entry.target.isEmpty() || entry.replace)) {
			activate = [=] { run(target); };
		}
		if (entry.target.isEmpty()) {
			auto row = PluginPopupMenuRow{ entry.text, std::move(activate), entry.anchor };
			if (location == Location::Message) {
				row.fallback = { u"select"_q, true };
			}
			for (auto i = 0; i < entry.submenu.size(); ++i) {
				row.submenu.emplace_back(entry.submenu[i], [=] {
					auto value = target;
					value.insert(u"submenu_index"_q, i);
					run(std::move(value));
				});
			}
			if (entry.dynamic) {
				row.ready = [=, ruleId = id](not_null<Ui::Menu::ItemBase*> item) {
					const auto action = item.get();
					QTimer::singleShot(0, action, [=] {
						auto &state = Get();
						const auto strong = session.get();
						const auto found = strong && itemId ? strong->data().message(itemId) : nullptr;
						const auto loaded = strong ? strong->data().peerLoaded(peerId) : nullptr;
						if (!loaded || (itemId && !found) || !menu->isVisible() || !state.items.contains(ruleId)
							|| InstallationUiActive() || Core::App().passcodeLocked()) return;
						const auto request = QString::number(++state.nextInfo);
						state.pending.emplace(request, PendingInfo{ ruleId, menu.get(), action });
						QObject::connect(action, &QObject::destroyed, [request] {
							Get().pending.erase(request);
						});
						auto value = target;
						value.insert(u"request"_q, request);
						Clicked(ruleId, strong, loaded, found,
							std::move(value), u"menu_info_open"_q);
					});
				};
			}
			rows.push_back(std::move(row));
		} else {
			edits.push_back({ entry.target, entry.text, std::move(activate), entry.anchor, entry.hide });
		}
	}
	ApplyPluginPopupMenuRules(menu, std::move(rows), std::move(edits));
}


void FillMessageMenu(
		not_null<Ui::PopupMenu*> menu,
		not_null<QWidget*> source,
		HistoryItem *item,
		MessageMenuContext context) {
	if (item) {
		FillPopup(menu, source, item->history()->peer, item, Location::Message,
			item->topicRootId().bare, std::move(context));
	}
}

void FillPeerPopupMenu(
		not_null<Ui::PopupMenu*> menu,
		PeerData *peer,
		const QString &location,
		qint64 topicId) {
	if (const auto source = menu->parentWidget()) {
		FillPopup(menu, source, peer, nullptr, ParseLocation(location), topicId, {});
	}
}

namespace Menus {

void SetEventSender(std::function<void(QJsonObject)> send) {
	Get().send = std::move(send);
}

void SetDescriber(Describer describer) {
	Get().describe = std::move(describer);
}

void SetOpener(Opener opener) {
	Get().open = std::move(opener);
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
	if (method == u"ui.menu.move"_q) {
		const auto i = state.items.find(ruleId);
		if (i == end(state.items) || i->second.location == Location::Main
			|| !i->second.target.isEmpty() || i->second.provider) {
			return;
		}
		const auto anchor = command.value(u"anchor"_q).toString();
		if (!anchor.isEmpty() && !IsMenuAction(i->second.location, anchor)) {
			throw std::runtime_error("Invalid popup menu anchor.");
		}
		i->second.anchor = { anchor, command.value(u"after"_q).toBool() };
	} else if (method == u"ui.menu.info"_q) {
		const auto request = command.value(u"request"_q).toString();
		const auto i = state.pending.find(request);
		if (i == end(state.pending) || i->second.rule != ruleId || !state.items.contains(ruleId)) return;
		const auto row = i->second;
		state.pending.erase(i);
		const auto text = command.value(u"text"_q).toString().trimmed();
		if (row.menu && row.menu->isVisible() && row.row && !text.isEmpty()
			&& text.size() <= kMaximumText && !InstallationUiActive()
			&& !Core::App().passcodeLocked()) {
			row.row->setText(text);
		}
	} else if (method == u"ui.menu.add"_q) {
		auto item = Item{
			.installationId = installationId,
			.location = ParseLocation(command.value(u"menu"_q).toString()),
			.text = command.value(u"text"_q).toString().trimmed(),
			.informational = command.value(u"informational"_q).toBool(),
			.target = command.value(u"target"_q).toString(),
			.when = command.value(u"when"_q).toString(),
			.anchor = { command.value(u"anchor"_q).toString(), command.value(u"after"_q).toBool() },
			.hide = command.value(u"hide"_q).toBool(),
			.replace = command.value(u"replace"_q).toBool(),
			.dynamic = command.value(u"dynamic"_q).toBool(),
			.provider = command.value(u"provider"_q).toBool(),
		};
		if (item.informational && item.location == Location::Main) {
			throw std::runtime_error(Tr(
				u"Informational rows require a popup menu."_q,
				u"Информационные строки доступны во всплывающих меню."_q).toStdString());
		}
		if (!item.when.isEmpty() && (item.location != Location::Message
				|| (item.when != u"text_selected"_q && item.when != u"messages_selected"_q))) {
			throw std::runtime_error(Tr(u"Invalid menu selection condition."_q,
				u"Некорректное условие выделения в меню."_q).toStdString());
		}
		const auto anchored = !item.anchor.action.isEmpty();
		const auto editing = !item.target.isEmpty();
		const auto changes = anchored || !item.text.isEmpty() || item.replace;
		if (item.provider) {
			if (item.location == Location::Main || item.informational || editing || anchored
				|| item.hide || item.replace || item.dynamic || !item.text.isEmpty()
				|| !command.value(u"submenu"_q).toArray().isEmpty()) {
				throw std::runtime_error(Tr(
					u"Dynamic menu providers require a popup menu."_q,
					u"Динамические обработчики меню доступны во всплывающих меню."_q).toStdString());
			}
		} else {
			if ((anchored && !IsMenuAction(item.location, item.anchor.action))
				|| (editing && (!IsMenuAction(item.location, item.target) || item.informational
					|| (item.target == item.anchor.action) || (item.hide == changes)))
				|| (!editing && (item.hide || item.replace))
				|| (item.dynamic && !item.informational)) {
				throw std::runtime_error(Tr(
					u"Invalid native menu rule."_q,
					u"Некорректное правило штатного меню."_q).toStdString());
			}
			if ((!editing && item.text.isEmpty()) || item.text.size() > kMaximumText) {
				throw std::runtime_error("Menu item text must have 1 to 64 characters.");
			}
		}
		for (const auto &kind : command.value(u"kinds"_q).toArray()) {
			const auto value = kind.toString();
			if (value != u"user"_q && value != u"chat"_q && value != u"channel"_q) {
				throw std::runtime_error("Chat kinds are user, chat and channel.");
			}
			item.kinds.insert(value);
		}
		const auto submenu = command.value(u"submenu"_q).toArray();
		if (!submenu.isEmpty()) {
			if (submenu.size() > 16 || item.location == Location::Main || editing || item.informational) {
				throw std::runtime_error(Tr(u"Invalid submenu."_q, u"Некорректное подменю."_q).toStdString());
			}
			for (const auto &value : submenu) {
				const auto label = value.toString().trimmed();
				if (label.isEmpty() || label.size() > kMaximumText) {
					throw std::runtime_error(Tr(u"Invalid submenu label."_q,
						u"Некорректная подпись подменю."_q).toStdString());
				}
				item.submenu.push_back(label);
			}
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
		std::erase_if(state.pending, [&](const auto &entry) { return entry.second.rule == ruleId; });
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
	std::erase_if(state.pending, [&](const auto &entry) {
		return !state.items.contains(entry.second.rule);
	});
}

} // namespace Menus
} // namespace Ovygram
