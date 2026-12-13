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

struct TextWithEntities;

namespace Ovygram {

enum class ProfilePeerKind { User, Group, Channel };

[[nodiscard]] rpl::producer<QString> ProfileRegistrationValue(
	quint64 userId,
	rpl::producer<QDate> telegramMonth);

[[nodiscard]] std::vector<object_ptr<Ui::SlideWrap<Ui::VerticalLayout>>> MakeProfileInfo(
	QWidget *parent,
	ProfilePeerKind kind,
	QString id,
	rpl::producer<QString> registration = nullptr);

void AppendJoinDate(TextWithEntities &about, const QString &label, int date, const QString &formatted = {});

struct MessageInfo {
	std::vector<std::pair<QString, QString>> rows;
	QString text;
	bool allowCopy = true;
	rpl::producer<std::pair<QString, QString>> mediaDate;
};

void AddLocalHideMenuItem(
	not_null<Ui::PopupMenu*> menu,
	Fn<void()> activate);
[[nodiscard]] QString HiddenMessagesTitle();
[[nodiscard]] QString ShowAllHiddenMessagesText();
void AddHiddenMessagesMenuItem(
	not_null<Ui::PopupMenu*> menu,
	Fn<void()> activate);
void AddHiddenMessageActions(
	not_null<Ui::PopupMenu*> menu,
	Fn<void()> restore,
	Fn<void()> jump);

void AddMessageInfoMenuItem(
	not_null<Ui::PopupMenu*> menu,
	Fn<void()> activate);
void BuildMessageInfoBox(not_null<Ui::GenericBox*> box, MessageInfo info);

} // namespace Ovygram
