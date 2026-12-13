#pragma once

#include "ui/style/style_core_types.h"

#include <QtCore/QString>

#include <vector>

namespace Ui {
class PopupMenu;
namespace Menu {
class ItemBase;
} // namespace Menu
} // namespace Ui

namespace Ovygram {

[[nodiscard]] inline bool MatchesPluginMessageMenuSelection(
		const QString &when,
		bool hasText,
		bool hasMessages) {
	return when.isEmpty()
		|| (when == QStringLiteral("text_selected") && hasText)
		|| (when == QStringLiteral("messages_selected") && hasMessages);
}


struct PluginPopupMenuAnchor {
	QString action;
	bool after = false;
};

struct PluginPopupMenuRow {
	QString text;
	Fn<void()> activate;
	PluginPopupMenuAnchor anchor;
	Fn<void(not_null<Ui::Menu::ItemBase*>)> ready;
	PluginPopupMenuAnchor fallback;
	std::vector<std::pair<QString, Fn<void()>>> submenu;
};

struct PluginPopupMenuEdit {
	QString action;
	QString text;
	Fn<void()> activate;
	PluginPopupMenuAnchor anchor;
	bool hide = false;
};

void AddNamedPopupMenuAction(
	not_null<Ui::PopupMenu*> menu,
	const QString &id,
	const QString &text,
	Fn<void()> activate,
	const style::icon *icon);

// Apply edits before insertions, while the popup is still being built.
// Rows without an action are informational and skipped by menu navigation.
void ApplyPluginPopupMenuRules(
	not_null<Ui::PopupMenu*> menu,
	std::vector<PluginPopupMenuRow> rows,
	std::vector<PluginPopupMenuEdit> edits = {});

} // namespace Ovygram
