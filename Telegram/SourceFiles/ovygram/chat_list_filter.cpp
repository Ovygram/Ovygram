#include "ovygram/chat_list_filter.h"
#include "window/window_session_controller.h"
#include "ovygram/plugin_widgets.h"
#include "window/window_controller.h"
#include "mainwindow.h"

#include "core/application.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "dialogs/dialogs_entry.h"
#include "history/history.h"
#include "main/main_account.h"
#include "main/main_domain.h"
#include "main/main_session.h"

#include <QtCore/QJsonArray>

#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <vector>

namespace Ovygram {
namespace {

struct Rule {
	QString installationId;
	QString accountId;
	std::set<QString> chatIds;
	bool locked = false;
};

std::map<QString, Rule> &Rules() {
	static auto result = std::map<QString, Rule>();
	return result;
}

[[nodiscard]] Main::Session *FindSession(const QString &accountId) {
	for (const auto &entry : Core::App().domain().accounts()) {
		const auto session = entry.account->maybeSession();
		if (session && QString::number(session->uniqueId()) == accountId) {
			return session;
		}
	}
	return nullptr;
}

// Lets Telegram re-check whether each chat belongs to the chat list.
void Refresh(const QString &accountId, const std::set<QString> &chatIds) {
	const auto session = FindSession(accountId);
	if (!session) {
		return;
	}
	for (const auto &chatId : chatIds) {
		const auto peerId = PeerId(chatId.toULongLong());
		if (const auto history = session->data().historyLoaded(peerId)) {
			history->updateChatListExistence();
		}
	}
}

} // namespace

bool HiddenFromChatList(not_null<Dialogs::Entry*> entry) {
	const auto &rules = Rules();
	if (rules.empty()) {
		return false;
	}
	const auto history = entry->asHistory();
	if (!history) {
		return false;
	}
	const auto accountId = QString::number(history->session().uniqueId());
	const auto chatId = QString::number(history->peer->id.value);
	for (const auto &[id, rule] : rules) {
		if (rule.accountId == accountId && rule.chatIds.contains(chatId)) {
			return true;
		}
	}
	return false;
}

namespace ChatListFilter {

namespace {
Window::SessionController *OpeningWindow = nullptr;
PeerData *OpeningPeer = nullptr;
} // namespace

bool Locked(PeerData *peer) {
	if (!peer || Rules().empty()) {
		return false;
	}
	for (const auto &[id, rule] : Rules()) {
		if (rule.locked && rule.accountId == QString::number(peer->session().uniqueId())
				&& rule.chatIds.contains(QString::number(peer->id.value))) {
			return true;
		}
	}
	return false;
}

bool Blocked(not_null<Window::SessionController*> window, PeerData *peer) {
	return Locked(peer) && !(OpeningWindow == window.get() && OpeningPeer == peer)
		&& window->activeChatCurrent().peer() != peer;
}

void Open(const Rule &rule, const QJsonObject &command) {
	if (!rule.locked || Core::App().passcodeLocked() || Core::App().screenIsLocked()) {
		return;
	}
	const auto session = FindSession(rule.accountId);
	const auto target = command.value(u"window"_q);
	const auto widget = Widgets::Resolve(target);
	if (!session || (!target.toString().isEmpty() && !widget)) {
		return;
	}
	const auto chat = *rule.chatIds.begin();
	for (const auto &[id, other] : Rules()) {
		if (other.locked && other.accountId == rule.accountId
				&& other.installationId != rule.installationId && other.chatIds.contains(chat)) {
			return;
		}
	}
	const auto peer = session->data().peerLoaded(PeerId(chat.toULongLong()));
	auto window = static_cast<Window::SessionController*>(nullptr);
	for (const auto candidate : Core::App().windowStack()) {
		const auto controller = candidate->sessionController();
		if (controller && &controller->session() == session
				&& (!widget || candidate->widget()->window() == widget->window())) {
			window = controller;
			break;
		}
	}
	if (!peer || !window) {
		return;
	}
	const auto reset = gsl::finally([] {
		OpeningWindow = nullptr;
		OpeningPeer = nullptr;
	});
	OpeningWindow = window;
	OpeningPeer = peer;
	window->showPeerHistory(peer->id, Window::SectionShow::Way::ClearStack, ShowAtUnreadMsgId);
}

void Handle(const QJsonObject &command) {
	const auto method = command.value(u"method"_q).toString();
	const auto ruleId = command.value(u"rule_id"_q).toString();
	if (ruleId.isEmpty()) {
		throw std::runtime_error("A chat list rule needs an ID.");
	}
	auto &rules = Rules();
	const auto owner = command.value(u"installation_id"_q).toString();
	const auto previous = rules.find(ruleId);
	if (owner.isEmpty() || (previous != rules.end() && previous->second.installationId != owner)) {
		throw std::runtime_error("Invalid chat list rule owner.");
	}
	if (method == u"ui.chat_list.open"_q) {
		if (previous != rules.end()) {
			Open(previous->second, command);
		}
	} else if (method == u"ui.chat_list.hide"_q) {
		auto rule = Rule{
			.installationId = command.value(u"installation_id"_q).toString(),
			.accountId = command.value(u"account_id"_q).toString(),
		};
		for (const auto &value : command.value(u"chat_ids"_q).toArray()) {
			rule.chatIds.insert(value.toString());
		}
		rule.locked = command.value(u"locked"_q).toBool();
		if (rule.locked && rule.chatIds.size() != 1) {
			throw std::runtime_error("Invalid chat lock.");
		}
		if (rule.accountId.isEmpty() || rule.chatIds.empty()) {
			throw std::runtime_error("A chat list rule needs account_id and chats.");
		}
		auto refresh = rule.chatIds;
		auto previous = std::optional<Rule>();
		if (const auto old = rules.find(ruleId); old != end(rules)) {
			if (old->second.accountId == rule.accountId) {
				refresh.insert(
					begin(old->second.chatIds),
					end(old->second.chatIds));
			} else {
				previous = std::move(old->second);
			}
		}
		const auto accountId = rule.accountId;
		const auto locked = rule.locked;
		rules[ruleId] = std::move(rule);
		Refresh(accountId, refresh);
		if (const auto session = FindSession(accountId); locked && session) {
			const auto windows = session->windows();
			for (const auto window : windows) {
				const auto peer = window->activeChatCurrent().peer();
				if (peer && refresh.contains(QString::number(peer->id.value)) && Locked(peer)) {
					window->clearSectionStack();
				}
			}
		}
		if (previous) {
			// The rule moved to another account: show the old one's chats.
			Refresh(previous->accountId, previous->chatIds);
		}
	} else if (method == u"ui.chat_list.unhide"_q) {
		const auto i = rules.find(ruleId);
		if (i != end(rules)) {
			auto rule = std::move(i->second);
			rules.erase(i);
			Refresh(rule.accountId, rule.chatIds);
		}
	} else {
		throw std::runtime_error("Unknown chat list command.");
	}
}

void RemovePlugin(const QString &installationId) {
	auto removed = std::vector<Rule>();
	auto &rules = Rules();
	for (auto i = begin(rules); i != end(rules);) {
		if (i->second.installationId == installationId) {
			removed.push_back(std::move(i->second));
			i = rules.erase(i);
		} else {
			++i;
		}
	}
	for (const auto &rule : removed) {
		Refresh(rule.accountId, rule.chatIds);
	}
}

} // namespace ChatListFilter
} // namespace Ovygram
