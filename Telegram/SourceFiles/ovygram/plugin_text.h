#pragma once

#include "rpl/producer.h"

#include <QtCore/QString>
#include <optional>

class HistoryItem;
class PeerData;
class QJsonObject;
struct TextWithEntities;

namespace Ovygram::PluginText {

[[nodiscard]] std::optional<QString> Get(
	const PeerData *peer,
	const QString &field,
	const HistoryItem *item = nullptr);
[[nodiscard]] int Revision();
[[nodiscard]] rpl::producer<TextWithEntities> ProfileValue(
	const PeerData *peer,
	const QString &field,
	rpl::producer<TextWithEntities> original);
void Handle(const QJsonObject &command);
void RemovePlugin(const QString &installationId);

} // namespace Ovygram::PluginText
