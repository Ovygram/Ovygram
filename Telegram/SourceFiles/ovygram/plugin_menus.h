#pragma once

#include "data/data_msg_id.h"
#include "ui/text/text_entity.h"

#include <QtCore/QJsonObject>

#include <functional>
#include <vector>

class PeerData;
class HistoryItem;
class QWidget;

namespace Main {
class Session;
} // namespace Main

namespace Ui {
class PopupMenu;
class VerticalLayout;
namespace Menu {
struct MenuCallback;
} // namespace Menu
} // namespace Ui

namespace Window {
class SessionController;
} // namespace Window

namespace Ovygram {

// Called by Telegram menus (the only upstream-facing part). Each adds the
// items plugins registered for that menu, after Telegram's own items.

// The side menu with Settings, Night mode and so on.
void FillMainMenu(
	not_null<Ui::VerticalLayout*> menu,
	not_null<Window::SessionController*> controller);

// The chat menu: "⋮" in the chat top bar and the chat list context menu.
void FillChatMenu(PeerData *peer, const Ui::Menu::MenuCallback &addAction);

// The profile's own menu, distinct from the chat menu.
void FillProfileMenu(PeerData *peer, const Ui::Menu::MenuCallback &addAction);

struct MessageMenuContext {
	std::vector<FullMsgId> selected;
	TextWithEntities selectedText;
};

// The message context menu in either history implementation. The source is
// the history widget that owns the popup, even when the popup has focus.
void FillMessageMenu(
	not_null<Ui::PopupMenu*> menu,
	not_null<QWidget*> source,
	HistoryItem *item,
	MessageMenuContext context);

void FillPeerPopupMenu(
	not_null<Ui::PopupMenu*> menu,
	PeerData *peer,
	const QString &location,
	qint64 topicId = 0);

// Called by PluginUi.
namespace Menus {

// Describes a chat and a message as desktop.client does.
using Describer = std::function<QJsonObject(
	Main::Session &session,
	PeerData *peer,
	HistoryItem *item)>;

// Asks dynamic menu providers to contribute items and edits for one popup.
using Opener = std::function<QJsonObject(QJsonObject request)>;

void SetEventSender(std::function<void(QJsonObject)> send);
void SetDescriber(Describer describer);
void SetOpener(Opener opener);

// Shared by native menu and panel actions; describes the actual clicked
// account/peer, independently of the account currently focused elsewhere.
[[nodiscard]] QJsonObject DescribeContext(Main::Session &session, PeerData *peer, HistoryItem *item);

// "ui.menu.add" and "ui.menu.remove".
void Handle(const QJsonObject &command);
void RemovePlugin(const QString &installationId);

} // namespace Menus
} // namespace Ovygram
