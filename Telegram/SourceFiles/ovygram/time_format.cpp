#include "ovygram/time_format.h"

#ifndef OVYGRAM_UI_PREVIEW
#include "ovygram/extra_features.h"
#endif // !OVYGRAM_UI_PREVIEW

namespace Ovygram {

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
	result.insert(minuteEnd, QString(separator) + u"ss"_q);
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
#ifdef OVYGRAM_UI_PREVIEW
	return FormatTime(time, false, locale);
#else // OVYGRAM_UI_PREVIEW
	return FormatTime(
		time,
		ExtraFeatureEnabled(ExtraFeature::TimestampSeconds),
		locale);
#endif // OVYGRAM_UI_PREVIEW
}

QString FormatDateTimeShort(
		const QDateTime &dateTime,
		const QLocale &locale) {
#ifdef OVYGRAM_UI_PREVIEW
	return FormatDateTimeShort(dateTime, false, locale);
#else // OVYGRAM_UI_PREVIEW
	return FormatDateTimeShort(
		dateTime,
		ExtraFeatureEnabled(ExtraFeature::TimestampSeconds),
		locale);
#endif // OVYGRAM_UI_PREVIEW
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
	return dateTime.date().toString(u"dd.MM.yy"_q) + QChar(' ') + timeText;
}

} // namespace Ovygram
