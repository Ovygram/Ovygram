#include "ovygram/plugin_popup_menu.h"

#include "ui/widgets/menu/menu_action.h"
#include "ui/widgets/popup_menu.h"
#include "styles/style_menu_icons.h"
#include "styles/style_plugin_management.h"

#include <QtGui/QAction>

namespace Ovygram {

void AddPluginPopupMenuRows(
		not_null<Ui::PopupMenu*> menu,
		std::vector<PluginPopupMenuRow> rows) {
	if (rows.empty()) {
		return;
	}
	if (!menu->empty()) {
		menu->addSeparator();
	}
	for (auto &row : rows) {
		if (row.activate) {
			menu->addAction(row.text, std::move(row.activate), &st::menuIconCustomize);
		} else {
			const auto action = new QAction(row.text, menu->menu());
			action->setEnabled(false);
			menu->addAction(base::make_unique_q<Ui::Menu::Action>(
				menu->menu(), st::pluginMessageMenuInfo, action, nullptr, nullptr));
		}
	}
}

} // namespace Ovygram
