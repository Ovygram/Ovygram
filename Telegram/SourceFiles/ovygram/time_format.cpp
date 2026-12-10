#include "ovygram/time_format.h"

#include <atomic>

namespace Ovygram {
namespace {

std::atomic<bool (*)()> TimestampSecondsReader = nullptr;

[[nodiscard]] bool TimestampSecondsEnabled() {
	const auto reader = TimestampSecondsReader.load(std::memory_order_relaxed);
	return reader && reader();
}

} // namespace

void SetTimestampSecondsReader(bool (*reader)()) {
	TimestampSecondsReader.store(reader, std::memory_order_relaxed);
}

QString AddSecondsToTimeFormat(const QString &format) {
	auto inQuote = false;
	auto minuteStart = -1;
	auto minuteEnd = -1;
	auto minuteDone = false;
	for (auto i = 0; i < format.size(); ++i) {
		const auto ch = format[i];
		if (ch == QChar('\'')) {
			inQuote = !inQuote;
			continue;
		}
		if (inQuote) {
			continue;
		}
		if (ch == QChar('s')) {
			return format;
		}
		if (ch == QChar('m')) {
			if (!minuteDone) {
				if (minuteStart < 0) {
					minuteStart = i;
				}
				minuteEnd = i + 1;
			}
		} else if (minuteStart >= 0) {
			minuteDone = true;
		}
	}
	if (minuteStart < 0) {
		return format;
	}
	const auto separator = (minuteStart > 0 && format[minuteStart - 1] == QChar('.'))
		? QChar('.')
		: QChar(':');
	auto result = format;
	result.insert(minuteEnd, QString(separator) + QStringLiteral("ss"));
	return result;
}

QString FormatTime(
		const QTime &time,
		bool withSeconds,
		const QLocale &locale) {
	if (!withSeconds) {
		return locale.toString(time, QLocale::ShortFormat);
	}
	return locale.toString(
		time,
		AddSecondsToTimeFormat(locale.timeFormat(QLocale::ShortFormat)));
}

QString FormatDateTimeShort(
		const QDateTime &dateTime,
		bool withSeconds,
		const QLocale &locale) {
	if (!withSeconds) {
		return locale.toString(dateTime, QLocale::ShortFormat);
	}
	return locale.toString(
		dateTime,
		AddSecondsToTimeFormat(locale.dateTimeFormat(QLocale::ShortFormat)));
}

QString FormatTime(const QTime &time, const QLocale &locale) {
	return FormatTime(time, TimestampSecondsEnabled(), locale);
}

QString FormatDateTimeShort(
		const QDateTime &dateTime,
		const QLocale &locale) {
	return FormatDateTimeShort(dateTime, TimestampSecondsEnabled(), locale);
}

QString FormatForwardedDate(
		const QDateTime &dateTime,
		bool withSeconds,
		bool alwaysFull,
		const QLocale &locale) {
	const auto timeText = FormatTime(dateTime.time(), withSeconds, locale);
	if (!alwaysFull && dateTime.date() == QDate::currentDate()) {
		return timeText;
	}
	return dateTime.date().toString(QStringLiteral("dd.MM.yy"))
		+ QChar(' ')
		+ timeText;
}

} // namespace Ovygram
