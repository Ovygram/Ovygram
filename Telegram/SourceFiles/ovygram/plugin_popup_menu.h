#pragma once

#include <QtCore/QString>

#include <vector>

namespace Ui {
class PopupMenu;
} // namespace Ui

namespace Ovygram {

struct PluginPopupMenuRow {
	QString text;
	Fn<void()> activate;
};

// Rows without an action are informational and skipped by menu navigation.
void AddPluginPopupMenuRows(
	not_null<Ui::PopupMenu*> menu,
	std::vector<PluginPopupMenuRow> rows);

} // namespace Ovygram
