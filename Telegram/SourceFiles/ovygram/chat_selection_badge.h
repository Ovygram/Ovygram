#pragma once

#include "ui/style/style_core.h"

#include <QtGui/QPainter>
#include <QtGui/QPolygon>

namespace Ovygram {

inline void PaintMarkedChatBadge(
		QPainter &p,
		QPoint avatarBottom,
		QColor border,
		QColor fill,
		bool rtl = false) {
	const auto size = style::ConvertScale(18);
	const auto left = avatarBottom.x() - (rtl ? size / 4 : 3 * size / 4);
	const auto rect = QRect(left, avatarBottom.y() - 3 * size / 4, size, size);
	p.save();
	p.setRenderHint(QPainter::Antialiasing);
	p.setPen(QPen(border, style::ConvertScale(2)));
	p.setBrush(fill);
	p.drawEllipse(rect);
	auto pen = QPen(Qt::white, style::ConvertScale(2));
	pen.setCapStyle(Qt::RoundCap);
	pen.setJoinStyle(Qt::RoundJoin);
	p.setPen(pen);
	const auto center = rect.center();
	const auto check = QPolygon({
		center + QPoint(-size / 4, 0),
		center + QPoint(-size / 12, size / 6),
		center + QPoint(size / 4, -size / 6),
	});
	p.drawPolyline(check);
	p.restore();
}

} // namespace Ovygram
