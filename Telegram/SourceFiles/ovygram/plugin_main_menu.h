#pragma once

#include "base/basic_types.h"

#include <QtCore/QString>

#include <vector>

namespace Ui {
class VerticalLayout;
} // namespace Ui

namespace Ovygram {

struct PluginMainMenuAction {
	QString text;
	Fn<void()> activate;
};

void AddPluginMainMenuGroup(
	not_null<Ui::VerticalLayout*> menu,
	std::vector<PluginMainMenuAction> actions);

} // namespace Ovygram
