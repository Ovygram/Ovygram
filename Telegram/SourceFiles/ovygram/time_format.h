#pragma once

#include <QtCore/QDateTime>
#include <QtCore/QLocale>
#include <QtCore/QString>
#include <QtCore/QTime>

namespace Ovygram {

// The Ovygram app can supply its settings reader; other consumers use short time.
void SetTimestampSecondsReader(bool (*reader)());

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

} // namespace Ovygram
