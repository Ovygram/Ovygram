#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QDataStream>
#include <QtCore/QIODevice>

#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <utility>
#include <vector>

struct PollData;

namespace Ovygram {

struct CachedPollResults {
	qint64 lastActive = 0;
	qint32 totalVoters = 0;
	std::vector<std::pair<QByteArray, qint32>> options;
};

class PollResultsStore final {
public:
	static constexpr auto kMagic = quint32(0x4F565043); // 'OVPC'
	static constexpr auto kVersion = quint32(1);
	static constexpr auto kTtlSeconds = qint64(14) * 24 * 3600;
	static constexpr auto kTouchIntervalSeconds = qint64(3600);
	static constexpr auto kFutureSkewSeconds = qint64(86400);
	static constexpr auto kMaxEntries = 2048;
	static constexpr auto kMaxOptionsPerPoll = quint32(64);

	[[nodiscard]] static bool IsExpired(qint64 lastActive, qint64 now) {
		return (lastActive <= 0)
			|| (now > lastActive && (now - lastActive) > kTtlSeconds)
			|| (lastActive > now + kFutureSkewSeconds);
	}

	bool load(const QByteArray &raw, qint64 now) {
		_entries.clear();
		if (raw.isEmpty()) {
			return false;
		}
		auto stream = QDataStream(raw);
		stream.setVersion(QDataStream::Qt_5_15);
		auto magic = quint32(0);
		auto version = quint32(0);
		auto count = quint32(0);
		stream >> magic >> version >> count;
		if (stream.status() != QDataStream::Ok
			|| magic != kMagic
			|| version != kVersion) {
			return true;
		}
		auto dirty = false;
		const auto limit = std::min(count, quint32(kMaxEntries * 2));
		if (count > limit) {
			dirty = true;
		}
		for (auto i = quint32(0); i != limit; ++i) {
			auto pollId = quint64(0);
			auto entry = CachedPollResults();
			auto optionCount = quint32(0);
			stream >> pollId >> entry.lastActive >> entry.totalVoters >> optionCount;
			if (stream.status() != QDataStream::Ok || optionCount > kMaxOptionsPerPoll) {
				dirty = true;
				break;
			}
			entry.options.reserve(optionCount);
			auto validOptions = (optionCount > 0 && entry.totalVoters > 0);
			for (auto j = quint32(0); j != optionCount; ++j) {
				auto option = QByteArray();
				auto votes = qint32(0);
				stream >> option >> votes;
				if (stream.status() != QDataStream::Ok) {
					validOptions = false;
					dirty = true;
					break;
				}
				if (option.isEmpty() || votes < 0) {
					validOptions = false;
				}
				entry.options.emplace_back(std::move(option), votes);
			}
			if (stream.status() != QDataStream::Ok) {
				break;
			}
			if (!pollId || !validOptions || IsExpired(entry.lastActive, now)) {
				dirty = true;
				continue;
			}
			_entries[pollId] = std::move(entry);
		}
		if (enforceLimit()) {
			dirty = true;
		}
		return dirty;
	}

	[[nodiscard]] QByteArray serialize() const {
		if (_entries.empty()) {
			return {};
		}
		auto result = QByteArray();
		auto stream = QDataStream(&result, QIODevice::WriteOnly);
		stream.setVersion(QDataStream::Qt_5_15);
		stream << kMagic << kVersion << quint32(_entries.size());
		for (const auto &[pollId, entry] : _entries) {
			stream << quint64(pollId)
				<< entry.lastActive
				<< entry.totalVoters
				<< quint32(entry.options.size());
			for (const auto &[option, votes] : entry.options) {
				stream << option << votes;
			}
		}
		return result;
	}

	bool prune(qint64 now) {
		auto changed = false;
		for (auto i = _entries.begin(); i != _entries.end();) {
			if (IsExpired(i->second.lastActive, now)) {
				i = _entries.erase(i);
				changed = true;
			} else {
				++i;
			}
		}
		if (enforceLimit()) {
			changed = true;
		}
		return changed;
	}

	bool put(
			uint64_t pollId,
			qint32 totalVoters,
			std::vector<std::pair<QByteArray, qint32>> options,
			qint64 now) {
		if (!pollId || totalVoters <= 0 || options.empty() || now <= 0) {
			return false;
		}
		auto changed = prune(now);
		const auto it = _entries.find(pollId);
		if (it != _entries.end()) {
			const auto sameData = (it->second.totalVoters == totalVoters)
				&& (it->second.options == options);
			if (sameData) {
				if (now - it->second.lastActive >= kTouchIntervalSeconds) {
					it->second.lastActive = now;
					return true;
				}
				return changed;
			}
		}
		_entries[pollId] = CachedPollResults{
			.lastActive = now,
			.totalVoters = totalVoters,
			.options = std::move(options),
		};
		enforceLimit();
		return true;
	}

	bool remove(uint64_t pollId) {
		return _entries.erase(pollId) > 0;
	}

	[[nodiscard]] std::optional<CachedPollResults> lookup(
			uint64_t pollId,
			qint64 now,
			bool *dirty = nullptr) {
		const auto it = _entries.find(pollId);
		if (it == _entries.end()) {
			return std::nullopt;
		}
		if (IsExpired(it->second.lastActive, now)) {
			_entries.erase(it);
			if (dirty) {
				*dirty = true;
			}
			return std::nullopt;
		}
		if (now > it->second.lastActive
			&& (now - it->second.lastActive) >= kTouchIntervalSeconds) {
			it->second.lastActive = now;
			if (dirty) {
				*dirty = true;
			}
		}
		return it->second;
	}

	[[nodiscard]] size_t size() const {
		return _entries.size();
	}

	[[nodiscard]] bool empty() const {
		return _entries.empty();
	}

private:
	bool enforceLimit() {
		if (_entries.size() <= size_t(kMaxEntries)) {
			return false;
		}
		auto order = std::vector<std::pair<qint64, uint64_t>>();
		order.reserve(_entries.size());
		for (const auto &[pollId, entry] : _entries) {
			order.emplace_back(entry.lastActive, pollId);
		}
		const auto excess = _entries.size() - size_t(kMaxEntries);
		std::nth_element(order.begin(), order.begin() + excess, order.end());
		for (auto i = size_t(0); i != excess; ++i) {
			_entries.erase(order[i].second);
		}
		return true;
	}

	std::map<uint64_t, CachedPollResults> _entries;
};

void SaveCachedPollResults(const PollData &poll, int totalVoters);
[[nodiscard]] bool RestoreCachedPollResults(PollData &poll, int totalVoters);
void RemoveCachedPollResults(const PollData &poll);

} // namespace Ovygram
