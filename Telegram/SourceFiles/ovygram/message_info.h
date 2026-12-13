#pragma once

class HistoryItem;
class History;

namespace Ui {
class PopupMenu;
} // namespace Ui

namespace Window {
class SessionController;
} // namespace Window

namespace Ovygram {

[[nodiscard]] bool LocallyHidden(not_null<HistoryItem*> item);
[[nodiscard]] int LocalPin(const History *history);
void AddChatTools(not_null<Window::SessionController*> controller,
	not_null<History*> history, Fn<void(QString, Fn<void()>)> add);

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
