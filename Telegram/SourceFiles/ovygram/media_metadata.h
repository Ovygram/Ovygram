#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QString>

namespace Ovygram {

struct MediaDate {
	enum class Kind { Unreadable, Missing, Recorded, Created, Tagged };
	Kind kind = Kind::Unreadable;
	QString value;
};

[[nodiscard]] MediaDate ReadMediaDate(
	const QString &path,
	const QByteArray &bytes);

} // namespace Ovygram
