#pragma once

#include <QtCore/QJsonObject>
#include <QtCore/QString>
#include <optional>

class HistoryItem;
class PeerData;

namespace Ovygram {

[[nodiscard]] bool HasPluginClientActions();

// A synchronous decision from the isolated plugin process. An absent
// decision leaves the normal client action in charge.
struct ClientActionDecision {
	bool cancelled = false;
	std::optional<QString> text;
	QString installationId;
};

[[nodiscard]] ClientActionDecision BeforeClientAction(
	const QString &action,
	PeerData *peer = nullptr,
	HistoryItem *item = nullptr,
	std::optional<QString> text = std::nullopt,
	QJsonObject details = {});

[[nodiscard]] bool BeforePluginOpenAttachment(HistoryItem *item, const QString &path);

void PluginInterfaceEvent(
	const QString &name,
	PeerData *peer = nullptr,
	QJsonObject details = {});
void PluginLinkOpened(const QString &url, bool handled, PeerData *peer = nullptr);

} // namespace Ovygram
