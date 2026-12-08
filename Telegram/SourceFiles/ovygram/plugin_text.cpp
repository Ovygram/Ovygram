#include "ovygram/plugin_text.h"

#include "core/application.h"
#include "data/data_changes.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "history/history.h"
#include "history/history_item.h"
#include "main/main_account.h"
#include "main/main_domain.h"
#include "main/main_session.h"
#include "ovygram/i18n.h"
#include "ui/text/text_entity.h"
#include "rpl/combine.h"
#include "rpl/event_stream.h"
#include "rpl/map.h"

#include <QtCore/QJsonObject>
#include <map>
#include <vector>
#include <stdexcept>

namespace Ovygram::PluginText {
namespace {

struct Rule {
	QString owner;
	QString account;
	PeerId peer;
	MsgId message;
	QString field;
	QString text;
	int sequence = 0;
};

std::map<QString, Rule> Rules;
int RevisionCounter = 0;
rpl::event_stream<> Changes;

void Refresh(const Rule &rule) {
	++RevisionCounter;
	for (const auto &entry : Core::App().domain().accounts()) {
		const auto session = entry.account->maybeSession();
		if (!session || QString::number(session->uniqueId()) != rule.account) continue;
		if (rule.message) {
			if (const auto item = session->data().message(rule.peer, rule.message)) {
				session->data().requestItemTextRefresh(item);
			}
		} else if (const auto peer = session->data().peerLoaded(rule.peer)) {
			session->changes().peerUpdated(peer, Data::PeerUpdate::Flag::Name);
		}
		break;
	}
	Changes.fire({});
}

} // namespace

std::optional<QString> Get(const PeerData *peer, const QString &field, const HistoryItem *item) {
	if (Rules.empty() || !peer) return std::nullopt;
	const auto account = QString::number(peer->session().uniqueId());
	const auto message = item ? item->id : MsgId();
	const Rule *latest = nullptr;
	for (const auto &[id, rule] : Rules) {
		if (rule.peer == peer->id && rule.message == message && rule.account == account
				&& rule.field == field && (!latest || rule.sequence > latest->sequence)) {
			latest = &rule;
		}
	}
	return latest ? std::optional<QString>(latest->text) : std::nullopt;
}

int Revision() {
	return RevisionCounter;
}

rpl::producer<TextWithEntities> ProfileValue(
		const PeerData *peer,
		const QString &field,
		rpl::producer<TextWithEntities> original) {
	return rpl::combine(std::move(original), Changes.events_starting_with({}))
		| rpl::map([=](const TextWithEntities &value, auto...) {
			if (value.text.isEmpty() && field != u"profile_about"_q
				&& !field.startsWith(u"profile_row_"_q)) {
				return value;
			}
			const auto replacement = Get(peer, field);
			return replacement ? TextWithEntities{ *replacement } : value;
		});
}

void Handle(const QJsonObject &command) {
	const auto owner = command.value(u"installation_id"_q).toString();
	const auto id = command.value(u"rule_id"_q).toString();
	const auto found = Rules.find(id);
	if (owner.isEmpty() || id.isEmpty() || (found != end(Rules) && found->second.owner != owner)) {
		throw std::runtime_error(Tr(u"Text rule owner mismatch."_q, u"Чужое правило подмены текста."_q).toStdString());
	}
	if (command.value(u"method"_q).toString() == u"ui.text_override.remove"_q) {
		if (found != end(Rules)) {
			const auto previous = found->second;
			Rules.erase(found);
			Refresh(previous);
		}
		return;
	}
	const auto account = command.value(u"account_id"_q).toString();
	const auto peer = PeerId(command.value(u"chat_id"_q).toString().toULongLong());
	const auto message = MsgId(command.value(u"message_id"_q).toInteger());
	const auto field = command.value(u"field"_q).toString();
	const auto text = command.value(u"text"_q);
	const auto profile = field == u"profile_phone"_q || field == u"profile_username"_q
		|| field == u"profile_about"_q || field == u"profile_row_1"_q
		|| field == u"profile_row_2"_q || field == u"profile_row_3"_q;
	const auto allowed = message ? field == u"message_text"_q
		: field == u"dialog_name"_q || field == u"chat_title"_q || field == u"chat_subtitle"_q || profile;
	if (account.isEmpty() || !peer.value || !allowed || !text.isString()
		|| text.toString().size() > (message ? 4096 : 512)
		|| (found == end(Rules) && Rules.size() >= 256)) {
		throw std::runtime_error(Tr(u"Invalid text override."_q, u"Некорректная подмена текста."_q).toStdString());
	}
	const auto previous = found == end(Rules) ? std::nullopt : std::optional<Rule>(found->second);
	const auto rule = Rule{ owner, account, peer, message, field, text.toString(), RevisionCounter + 1 };
	Rules[id] = rule;
	if (previous && (previous->account != account || previous->peer != peer || previous->message != message)) {
		Refresh(*previous);
	}
	Refresh(rule);
}

void RemovePlugin(const QString &installationId) {
	auto removed = std::vector<Rule>();
	std::erase_if(Rules, [&](const auto &entry) {
		if (entry.second.owner != installationId) return false;
		removed.push_back(entry.second);
		return true;
	});
	for (const auto &rule : removed) Refresh(rule);
}

} // namespace Ovygram::PluginText
