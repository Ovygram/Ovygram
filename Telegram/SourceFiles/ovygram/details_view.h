#pragma once

#include <QtCore/QDate>
#include <QtCore/QString>
#include <rpl/producer.h>

#include <utility>
#include <vector>

#include "base/object_ptr.h"

namespace Ui {
class GenericBox;
class PopupMenu;
class VerticalLayout;
template <typename Widget>
class SlideWrap;
} // namespace Ui

namespace Ovygram {

enum class ProfilePeerKind { User, Group, Channel };

[[nodiscard]] object_ptr<Ui::SlideWrap<Ui::VerticalLayout>> MakeProfileInfo(
	QWidget *parent,
	ProfilePeerKind kind,
	QString id,
	rpl::producer<QDate> registration = nullptr);

struct MessageInfo {
	std::vector<std::pair<QString, QString>> rows;
	QString text;
	bool allowCopy = true;
};

void AddMessageInfoMenuItem(
	not_null<Ui::PopupMenu*> menu,
	Fn<void()> activate);
void BuildMessageInfoBox(not_null<Ui::GenericBox*> box, MessageInfo info);

} // namespace Ovygram
