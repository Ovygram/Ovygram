#pragma once

#include <QtCore/QJsonObject>
#include <QtCore/QString>
#include <rpl/producer.h>

#include <optional>

class HistoryItem;
namespace Ui { class VerticalLayout; }
namespace Window { class SessionController; }

namespace Ovygram::Keywords {

inline constexpr auto MaxRules = 64;

void Setup(
	not_null<Ui::VerticalLayout*> layout,
	not_null<Window::SessionController*> window);
void BuildPage(
	not_null<Ui::VerticalLayout*> layout,
	rpl::producer<bool> enabled,
	Fn<void(bool)> setEnabled,
	rpl::producer<QJsonObject> rules,
	Fn<void(QString, QJsonObject)> edit,
	Fn<void(QString, bool)> toggle);
void Deliver(not_null<HistoryItem*> item);
[[nodiscard]] bool Notify(not_null<HistoryItem*> item);
[[nodiscard]] std::optional<QString> NotificationText(not_null<HistoryItem*> item);

} // namespace Ovygram::Keywords
