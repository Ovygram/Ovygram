#pragma once

#include <QtCore/QJsonObject>

class PeerData;
namespace Window { class SessionController; }

namespace Dialogs {
class Entry;
} // namespace Dialogs

namespace Ovygram {

// Called from Dialogs::Entry::setChatListExistence(). A chat hidden by a
// plugin leaves the chat list and every folder the usual way.
[[nodiscard]] bool HiddenFromChatList(not_null<Dialogs::Entry*> entry);

namespace ChatListFilter {

// Installation-scoped hide, open and unhide commands.
[[nodiscard]] bool Locked(PeerData *peer);
[[nodiscard]] bool Blocked(not_null<Window::SessionController*> window, PeerData *peer);
void Handle(const QJsonObject &command);
void RemovePlugin(const QString &installationId);

} // namespace ChatListFilter
} // namespace Ovygram
