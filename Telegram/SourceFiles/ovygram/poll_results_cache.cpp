#include "ovygram/poll_results_cache.h"

#include "base/unixtime.h"
#include "data/data_poll.h"
#include "main/main_session.h"
#include "ovygram/extra_features.h"
#include "storage/storage_account.h"

namespace Ovygram {
namespace {

constexpr auto kPollResultsCachePrefKey = "ovygram.pollResultsCache";

[[nodiscard]] std::map<Main::Session*, PollResultsStore> &Stores() {
	static auto stores = std::map<Main::Session*, PollResultsStore>();
	return stores;
}

void Persist(not_null<Main::Session*> session, const PollResultsStore &store) {
	if (store.empty()) {
		session->local().clearPref(kPollResultsCachePrefKey);
	} else {
		session->local().writePref<QByteArray>(
			kPollResultsCachePrefKey,
			store.serialize());
	}
}

[[nodiscard]] PollResultsStore &StoreFor(
		not_null<Main::Session*> session,
		qint64 now) {
	auto &stores = Stores();
	if (const auto it = stores.find(session.get()); it != stores.end()) {
		return it->second;
	}
	auto store = PollResultsStore();
	const auto raw = session->local().readPref<QByteArray>(
		kPollResultsCachePrefKey);
	if (store.load(raw, now)) {
		Persist(session, store);
	}
	session->lifetime().add([ptr = session.get()] {
		Stores().erase(ptr);
	});
	return stores.emplace(session.get(), std::move(store)).first->second;
}

[[nodiscard]] bool VotesConsistent(
		const PollData &poll,
		int totalVoters,
		int64 sum) {
	return poll.multiChoice() ? (sum >= totalVoters) : (sum == totalVoters);
}

} // namespace

void SaveCachedPollResults(const PollData &poll, int totalVoters) {
	if (!ExtraFeatureEnabled(ExtraFeature::PollResults)
		|| poll.closed()
		|| poll.hideResultsUntilClose()
		|| totalVoters <= 0
		|| poll.answers.empty()) {
		return;
	}
	auto options = std::vector<std::pair<QByteArray, qint32>>();
	options.reserve(poll.answers.size());
	auto sum = int64(0);
	for (const auto &answer : poll.answers) {
		if (!answer.votesKnown
			|| answer.votes < 0
			|| answer.votes > totalVoters
			|| answer.option.isEmpty()) {
			return;
		}
		sum += answer.votes;
		options.emplace_back(answer.option, qint32(answer.votes));
	}
	if (!VotesConsistent(poll, totalVoters, sum)) {
		return;
	}
	const auto now = qint64(base::unixtime::now());
	const auto session = &poll.session();
	auto &store = StoreFor(session, now);
	if (store.put(poll.id, qint32(totalVoters), std::move(options), now)) {
		Persist(session, store);
	}
}

bool RestoreCachedPollResults(PollData &poll, int totalVoters) {
	if (!ExtraFeatureEnabled(ExtraFeature::PollResults)
		|| poll.closed()
		|| poll.hideResultsUntilClose()
		|| totalVoters <= 0
		|| poll.answers.empty()) {
		return false;
	}
	auto alreadyKnown = true;
	auto currentSum = int64(0);
	for (const auto &answer : poll.answers) {
		if (!answer.votesKnown || answer.votes < 0 || answer.votes > totalVoters) {
			alreadyKnown = false;
			break;
		}
		currentSum += answer.votes;
	}
	const auto now = qint64(base::unixtime::now());
	const auto session = &poll.session();
	auto &store = StoreFor(session, now);
	auto dirty = false;
	const auto cached = store.lookup(poll.id, now, &dirty);
	if (dirty) {
		Persist(session, store);
	}
	if (alreadyKnown && VotesConsistent(poll, totalVoters, currentSum)) {
		return false;
	}
	if (!cached || cached->totalVoters != totalVoters) {
		return false;
	}
	auto restored = std::vector<qint32>(poll.answers.size(), 0);
	auto matched = size_t(0);
	auto sum = int64(0);
	for (auto i = size_t(0); i != poll.answers.size(); ++i) {
		const auto &option = poll.answers[i].option;
		const auto it = std::find_if(
			cached->options.begin(),
			cached->options.end(),
			[&](const auto &entry) { return entry.first == option; });
		if (it != cached->options.end()) {
			if (it->second < 0 || it->second > totalVoters) {
				return false;
			}
			restored[i] = it->second;
			sum += it->second;
			++matched;
		}
	}
	const auto allMatched = (matched == poll.answers.size());
	const auto singleChoiceComplete = (!poll.multiChoice()
		&& matched > 0
		&& sum == totalVoters);
	if ((!allMatched && !singleChoiceComplete)
		|| !VotesConsistent(poll, totalVoters, sum)) {
		return false;
	}
	auto changed = false;
	for (auto i = size_t(0); i != poll.answers.size(); ++i) {
		auto &answer = poll.answers[i];
		if (!answer.votesKnown) {
			answer.votesKnown = true;
			changed = true;
		}
		if (answer.votes != restored[i]) {
			answer.votes = restored[i];
			changed = true;
		}
	}
	return changed;
}

void RemoveCachedPollResults(const PollData &poll) {
	const auto now = qint64(base::unixtime::now());
	const auto session = &poll.session();
	auto &store = StoreFor(session, now);
	if (store.remove(poll.id)) {
		Persist(session, store);
	}
}

} // namespace Ovygram
