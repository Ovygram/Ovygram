#include "ovygram/keywords.h"

#include "apiwrap.h"
#include "api/api_common.h"
#include "base/flat_set.h"
#include "boxes/peer_list_box.h"
#include "boxes/peer_list_controllers.h"
#include "data/data_chat_participant_status.h"
#include "data/data_session.h"
#include "data/data_forum_topic.h"
#include "data/data_forum.h"
#include "data/data_peer.h"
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

#include <QtCore/QHash>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QUuid>

#include <vector>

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

class KeywordChatsPicker final : public ChatsListBoxController {
public:
	KeywordChatsPicker(
		not_null<Main::Session*> session,
		std::vector<PeerId> preselected,
		QString title)
	: ChatsListBoxController(session)
	, _session(session)
	, _preselected(std::move(preselected))
	, _title(std::move(title)) {
	}

	Main::Session &session() const override {
		return *_session;
	}

	void rowClicked(not_null<PeerListRow*> row) override {
		const auto checked = row->checked();
		if (checked || delegate()->peerListSelectedRowsCount() < 100) {
			delegate()->peerListSetRowChecked(row, !checked);
		}
	}

protected:
	std::unique_ptr<Row> createRow(not_null<History*> history) override {
		const auto peer = history->peer;
		if (peer->isSelf() || ChatListFilter::Locked(peer)) {
			return nullptr;
		}
		return std::make_unique<Row>(history);
	}

	void prepareViewHook() override {
		delegate()->peerListSetTitle(rpl::single(_title));
		auto &owner = _session->data();
		auto peers = std::vector<not_null<PeerData*>>();
		peers.reserve(_preselected.size());
		for (const auto peerId : _preselected) {
			if (peerIsUser(peerId) || peerIsChat(peerId) || peerIsChannel(peerId)) {
				const auto peer = owner.peer(peerId);
				if (!peer->isSelf() && !ChatListFilter::Locked(peer)) {
					peers.push_back(peer);
				}
			}
		}
		delegate()->peerListAddSelectedPeers(peers);
	}

private:
	const not_null<Main::Session*> _session;
	std::vector<PeerId> _preselected;
	const QString _title;
};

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
		const auto pickChats = [=](int scope, QJsonArray current, Fn<void(QJsonArray)> done) {
			auto preselected = std::vector<PeerId>();
			auto savedNames = QHash<quint64, QString>();
			for (const auto &entry : current) {
				const auto obj = entry.toObject();
				const auto rawId = obj.value("id").toString().toULongLong();
				if (rawId) {
					preselected.push_back(PeerId(rawId));
					if (const auto name = obj.value("name").toString().trimmed(); !name.isEmpty()) {
						savedNames.insert(rawId, name);
					}
				}
			}
			const auto title = (scope == int(ChatScope::Include))
				? Tr(u"Watch only these chats", u"Искать только в чатах")
				: Tr(u"Exclude chats", u"Исключить чаты");
			window->show(Box<PeerListBox>(
				std::make_unique<KeywordChatsPicker>(&window->session(), std::move(preselected), title),
				[=](not_null<PeerListBox*> picker) {
					ProtectSurface(picker);
					picker->addButton(TrValue(u"Done"_q, u"Готово"_q), [=] {
						auto result = QJsonArray();
						for (const auto peer : picker->collectSelectedRows()) {
							auto name = peer->name().trimmed();
							if (name.isEmpty()) {
								name = savedNames.value(peer->id.value);
							}
							result.push_back(QJsonObject{
								{ u"id"_q, QString::number(peer->id.value) },
								{ u"name"_q, name },
							});
						}
						done(std::move(result));
						picker->closeBox();
					});
					picker->addButton(TrValue(u"Cancel"_q, u"Отмена"_q), [=] {
						picker->closeBox();
					});
				}), Ui::LayerOption::KeepOther);
		};
		Editor(box, rule, save, remove, pickChats);
	}), Ui::LayerOption::KeepOther);
}

QString MessageLink(not_null<HistoryItem*> item) {
	const auto source = item->history()->peer;
	if (source->isChannel()) {
		const auto username = source->username();
		if (!username.isEmpty()) {
			return u"https://t.me/%1/%2"_q.arg(username).arg(item->id.bare);
		}
		return u"https://t.me/c/%1/%2"_q.arg(peerToChannel(source->id).bare).arg(item->id.bare);
	}
	return u"#%1"_q.arg(item->id.bare);
}

QString BuildAlertText(
		const QJsonObject &rule,
		not_null<HistoryItem*> item,
		const QString &matched) {
	auto excerpt = item->originalText().text.trimmed();
	if (excerpt.size() > 300) {
		excerpt = excerpt.left(299) + QChar(0x2026);
	}
	return FormatAlertText(rule.value("template").toString(), TemplateValues{
		.keyword = matched,
		.chat = item->history()->peer->name(),
		.link = MessageLink(item),
		.sender = item->author()->name(),
		.text = excerpt,
	});
}

bool Eligible(not_null<HistoryItem*> item) {
	return item->isRegular() && !item->out() && !item->history()->peer->isSelf()
		&& item->history()->session().local().readPref<bool>(EnabledKey, true)
		&& !item->originalText().text.isEmpty()
		&& !ChatListFilter::Locked(item->history()->peer);
}

void SendAlert(not_null<Main::Session*> owner, FullMsgId key,
		QString ruleId, PeerId target, MsgId topic, bool resolveTopic) {
	const auto item = owner->data().message(key);
	const auto peer = owner->data().peerLoaded(target);
	if (!item || !Eligible(item) || !item->allowsForward() || item->isEphemeral()
			|| !peer || peer->starsPerMessage() || ChatListFilter::Locked(peer)) {
		return;
	}
	const auto text = item->originalText().text;
	if (text.startsWith(u"Keyword match · "_q) || text.startsWith(u"Совпадение · "_q)) {
		return;
	}
	const auto rule = Rules(*owner).value(ruleId).toObject();
	const auto mode = rule.value("mode").toInt();
	if (rule.isEmpty() || !mode || !rule.value("enabled").toBool()) {
		return;
	}
	const auto currentTarget = (mode == 1) ? owner->user()->id
		: PeerId(rule.value("target").toString().toULongLong());
	const auto currentTopic = MsgId(rule.value("topic").toString().toLongLong());
	const auto sourceId = item->history()->peer->id;
	const auto sourceTopic = item->topicRootId();
	if (currentTarget != target || currentTopic != topic
			|| (target == sourceId && topic == sourceTopic)
			|| !MatchesChat(rule, sourceId.value)) {
		return;
	}
	const auto matched = MatchedKeyword(rule, text);
	if (matched.isEmpty()) {
		return;
	}
	const auto history = owner->data().history(peer);
	const auto resolved = topic ? peer->forumTopicFor(topic) : nullptr;
	if (topic && !resolved) {
		if (const auto forum = peer->forum(); forum && resolveTopic) {
			forum->requestTopic(topic, crl::guard(owner.get(), [=] {
				SendAlert(owner, key, ruleId, target, topic, false);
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
	message.textWithTags.text = BuildAlertText(rule, item, matched);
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
	const auto peerId = item->history()->peer->id.value;
	const auto text = item->originalText().text;
	const auto rules = Rules(item->history()->session());
	for (const auto &value : rules) {
		const auto rule = value.toObject();
		if (rule.value("enabled").toBool() && rule.value("mode").toInt() == 0
				&& MatchesChat(rule, peerId)
				&& Matches(rule, text)) {
			return true;
		}
	}
	return false;
}

std::optional<QString> NotificationText(not_null<HistoryItem*> item) {
	if (!Eligible(item)) {
		return std::nullopt;
	}
	const auto peerId = item->history()->peer->id.value;
	const auto text = item->originalText().text;
	const auto rules = Rules(item->history()->session());
	for (const auto &value : rules) {
		const auto rule = value.toObject();
		if (!rule.value("enabled").toBool()
				|| rule.value("mode").toInt() != 0
				|| rule.value("template").toString().trimmed().isEmpty()
				|| !MatchesChat(rule, peerId)) {
			continue;
		}
		if (const auto matched = MatchedKeyword(rule, text); !matched.isEmpty()) {
			return BuildAlertText(rule, item, matched);
		}
	}
	return std::nullopt;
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
	const auto sourceId = item->history()->peer->id;
	const auto sourceTopic = item->topicRootId();
	const auto rules = Rules(session);
	auto sent = base::flat_set<std::pair<PeerId, MsgId>>();
	for (auto it = rules.constBegin(); it != rules.constEnd(); ++it) {
		const auto ruleId = it.key();
		const auto rule = it.value().toObject();
		const auto mode = rule.value("mode").toInt();
		if (!mode || !rule.value("enabled").toBool() || !MatchesChat(rule, sourceId.value)) {
			continue;
		}
		const auto matched = MatchedKeyword(rule, text);
		if (matched.isEmpty()) {
			continue;
		}
		const auto target = (mode == 1) ? session.user()->id
			: PeerId(rule.value("target").toString().toULongLong());
		const auto topic = MsgId(rule.value("topic").toString().toLongLong());
		if (!target || (target == sourceId && topic == sourceTopic)
				|| !sent.emplace(target, topic).second) {
			continue;
		}
		const auto key = item->fullId();
		crl::on_main(&session, [=, owner = &session] {
			SendAlert(owner, key, ruleId, target, topic, true);
		});
	}
}

} // namespace Ovygram::Keywords
