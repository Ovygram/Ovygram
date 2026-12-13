#include "ovygram/keywords.h"

#include "apiwrap.h"
#include "api/api_common.h"
#include "data/data_chat_participant_status.h"
#include "data/data_session.h"
#include "data/data_forum_topic.h"
#include "data/data_forum.h"
#include "data/data_user.h"
#include "history/history.h"
#include "history/history_item.h"
#include "main/main_session.h"
#include "ovygram/chat_list_filter.h"
#include "ovygram/keyword_view.h"
#include "ovygram/protected_ui.h"
#include "storage/storage_account.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_peer_menu.h"
#include "window/window_session_controller.h"

#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QUuid>

namespace Ovygram::Keywords {
namespace {

constexpr auto Key = "ovygram.keywordAlerts";
constexpr auto EnabledKey = "ovygram.keywordAlertsEnabled";

rpl::event_stream<Main::Session*> &Changes() {
	static auto changes = rpl::event_stream<Main::Session*>();
	return changes;
}

QJsonObject Rules(Main::Session &session) {
	const auto bytes = session.local().readPref<QByteArray>(Key);
	return bytes.isEmpty() ? QJsonObject() : QJsonDocument::fromJson(bytes).object();
}

void Save(not_null<Window::SessionController*> window, QString id, QJsonObject rule) {
	auto &session = window->session();
	auto rules = Rules(session);
	if (rule.isEmpty()) {
		rules.remove(id);
	} else {
		if (!rules.contains(id) && rules.size() >= MaxRules) {
			window->showToast(Tr(u"Rule limit reached", u"Достигнут лимит правил"));
			return;
		}
		rules.insert(id, rule);
	}
	session.local().writePref<QByteArray>(Key, QJsonDocument(rules).toJson(QJsonDocument::Compact));
	Changes().fire_copy(&session);
	window->showToast(Tr(u"Alerts updated", u"Уведомления обновлены"));
}

void Edit(not_null<Window::SessionController*> window, QString id, QJsonObject rule) {
	window->show(Box([=](not_null<Ui::GenericBox*> box) {
		ProtectSurface(box);
		const auto save = [=](QJsonObject updated) {
			if (updated.value("mode").toInt() != 2) {
				updated.remove("target");
				updated.remove("recipient");
				updated.remove("topic");
				Save(window, id, updated);
				return;
			}
			window->show(Window::PrepareChooseRecipientBox(&window->session(),
				[=](not_null<Data::Thread*> thread) {
					if (!Data::CanSendTexts(thread) || thread->peer()->starsPerMessage()) {
						window->showToast(Tr(u"Choose a chat where you can send for free",
							u"Выберите чат с бесплатной отправкой"));
						return false;
					}
					auto result = updated;
					result.insert("target", QString::number(thread->peer()->id.value));
					result.insert("recipient", thread->peer()->name());
					result.insert("topic", QString::number(thread->topicRootId().bare));
					Save(window, id, result);
					return true;
				}, TrValue(u"Send alerts to"_q, u"Куда отправлять уведомления"_q)),
				Ui::LayerOption::KeepOther);
		};
		auto remove = Fn<void()>();
		if (!rule.isEmpty()) {
			remove = [=] { Save(window, id, {}); };
		}
		Editor(box, rule, save, remove);
	}), Ui::LayerOption::KeepOther);
}

bool Eligible(not_null<HistoryItem*> item) {
	return item->isRegular() && !item->out() && !item->history()->peer->isSelf()
		&& item->history()->session().local().readPref<bool>(EnabledKey, true)
		&& !item->originalText().text.isEmpty()
		&& !ChatListFilter::Locked(item->history()->peer);
}

void SendAlert(not_null<Main::Session*> owner, FullMsgId key,
		PeerId target, MsgId topic, bool resolveTopic) {
	const auto item = owner->data().message(key);
	const auto peer = owner->data().peerLoaded(target);
	if (!item || !Eligible(item) || !item->allowsForward() || item->isEphemeral()
			|| !peer || peer->starsPerMessage() || ChatListFilter::Locked(peer)) {
		return;
	}
	const auto history = owner->data().history(peer);
	const auto resolved = topic ? peer->forumTopicFor(topic) : nullptr;
	if (topic && !resolved) {
		if (const auto forum = peer->forum(); forum && resolveTopic) {
			forum->requestTopic(topic, crl::guard(owner.get(), [=] {
				SendAlert(owner, key, target, topic, false);
			}));
		}
		return;
	}
	const auto thread = resolved ? static_cast<Data::Thread*>(resolved) : history.get();
	if (!Data::CanSendTexts(thread)) {
		return;
	}
	auto action = Api::SendAction(history);
	action.clearDraft = false;
	action.replyTo.topicRootId = topic;
	auto message = Api::MessageToSend(action);
	const auto source = item->history()->peer;
	const auto ref = source->isChannel()
		? u"https://t.me/c/%1/%2"_q.arg(peerToChannel(source->id).bare).arg(key.msg.bare)
		: u"#%1"_q.arg(key.msg.bare);
	message.textWithTags.text = Tr(u"Keyword match · ", u"Совпадение · ")
		+ source->name() + u"\n"_q + ref;
	message.webPage.removed = true;
	owner->api().sendMessage(std::move(message));
}

} // namespace

void Setup(
		not_null<Ui::VerticalLayout*> layout,
		not_null<Window::SessionController*> window) {
	const auto session = &window->session();
	const auto updates = [=] {
		return Changes().events_starting_with_copy(session)
			| rpl::filter([=](Main::Session *changed) { return changed == session; });
	};
	BuildPage(
		layout,
		updates() | rpl::map([=] { return session->local().readPref<bool>(EnabledKey, true); }),
		[=](bool enabled) {
			if (session->local().readPref<bool>(EnabledKey, true) != enabled) {
				session->local().writePref<bool>(EnabledKey, enabled);
				Changes().fire_copy(session);
			}
		},
		updates() | rpl::map([=] { return Rules(*session); }),
		[=](QString id, QJsonObject rule) {
			Edit(window, id.isEmpty() ? QUuid::createUuid().toString() : id, rule);
		},
		[=](QString id, bool checked) {
			auto rule = Rules(*session).value(id).toObject();
			if (!rule.isEmpty()) {
				rule.insert("enabled", checked);
				Save(window, id, rule);
			}
		});
}

bool Notify(not_null<HistoryItem*> item) {
	if (!Eligible(item)) {
		return false;
	}
	const auto rules = Rules(item->history()->session());
	for (const auto &value : rules) {
		const auto rule = value.toObject();
		if (rule.value("enabled").toBool() && rule.value("mode").toInt() == 0
				&& Matches(rule, item->originalText().text)) {
			return true;
		}
	}
	return false;
}

void Deliver(not_null<HistoryItem*> item) {
	if (!Eligible(item) || !item->allowsForward() || item->isEphemeral()) {
		return;
	}
	// Avoid a feedback loop between two accounts forwarding alerts to each other.
	const auto text = item->originalText().text;
	if (text.startsWith(u"Keyword match · "_q) || text.startsWith(u"Совпадение · "_q)) {
		return;
	}
	auto &session = item->history()->session();
	const auto rules = Rules(session);
	auto sent = base::flat_set<std::pair<PeerId, MsgId>>();
	for (const auto &value : rules) {
		const auto rule = value.toObject();
		const auto mode = rule.value("mode").toInt();
		if (!mode || !rule.value("enabled").toBool() || !Matches(rule, text)) {
			continue;
		}
		const auto target = (mode == 1) ? session.user()->id
			: PeerId(rule.value("target").toString().toULongLong());
		const auto topic = MsgId(rule.value("topic").toString().toLongLong());
		if (!target || !sent.emplace(target, topic).second) {
			continue;
		}
		const auto key = item->fullId();
		crl::on_main(&session, [=, owner = &session] {
			SendAlert(owner, key, target, topic, true);
		});
	}
}

} // namespace Ovygram::Keywords
