#pragma once

#include <QtCore/QDateTime>
#include <QtCore/QLocale>
#include <QtCore/QString>
#include <QtCore/QTime>

namespace Ovygram {

#if defined(OVYGRAM_ENABLED) || defined(OVYGRAM_UI_PREVIEW)

[[nodiscard]] QString AddSecondsToTimeFormat(const QString &format);

[[nodiscard]] QString FormatTime(
	const QTime &time,
	bool withSeconds,
	const QLocale &locale = QLocale());
[[nodiscard]] QString FormatDateTimeShort(
	const QDateTime &dateTime,
	bool withSeconds,
	const QLocale &locale = QLocale());

[[nodiscard]] QString FormatTime(
	const QTime &time,
	const QLocale &locale = QLocale());
[[nodiscard]] QString FormatDateTimeShort(
	const QDateTime &dateTime,
	const QLocale &locale = QLocale());

[[nodiscard]] QString FormatForwardedDate(
	const QDateTime &dateTime,
	bool withSeconds,
	bool alwaysFull,
	const QLocale &locale = QLocale());

#else // OVYGRAM_ENABLED || OVYGRAM_UI_PREVIEW

[[nodiscard]] inline QString FormatTime(
		const QTime &time,
		const QLocale &locale = QLocale()) {
	return locale.toString(time, QLocale::ShortFormat);
}

[[nodiscard]] inline QString FormatDateTimeShort(
		const QDateTime &dateTime,
		const QLocale &locale = QLocale()) {
	return locale.toString(dateTime, QLocale::ShortFormat);
}

#endif // OVYGRAM_ENABLED || OVYGRAM_UI_PREVIEW

} // namespace Ovygram
