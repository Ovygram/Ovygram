#pragma once

#include "data/data_types.h"
#include <rpl/producer.h>

class HistoryItem;
class History;
class PeerData;
class UserData;

namespace Ui {
class PopupMenu;
} // namespace Ui

namespace Window {
class SessionController;
} // namespace Window

namespace Data {
class Folder;
class Session;
} // namespace Data

namespace Ovygram {

[[nodiscard]] bool LocallyHidden(not_null<const HistoryItem*> item);
[[nodiscard]] int LocalPin(const History *history, FilterId filterId = {});
void SetLocalPin(not_null<History*> history, bool pinned, FilterId filterId);
void RememberOverflowPins(not_null<Data::Session*> data, Data::Folder *folder);
[[nodiscard]] MessageIdsList LocallyHiddenMessages(not_null<History*> history);
[[nodiscard]] rpl::producer<> LocallyHiddenChanges(not_null<History*> history);
void RestoreLocallyHidden(not_null<History*> history, FullMsgId id = {});
void AddHiddenMessagesAction(
	not_null<Ui::PopupMenu*> menu,
	not_null<Window::SessionController*> controller,
	not_null<History*> history);
void RequestJoinDate(not_null<PeerData*> group, not_null<UserData*> user,
	Fn<void(int)> show);

void AddLocalHideAction(
	not_null<Ui::PopupMenu*> menu,
	not_null<Window::SessionController*> controller,
	HistoryItem *item);

void AddMessageInfoAction(
	not_null<Ui::PopupMenu*> menu,
	not_null<Window::SessionController*> controller,
	HistoryItem *item,
	bool allowCopy);

} // namespace Ovygram
