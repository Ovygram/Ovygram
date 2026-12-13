#include "ovygram/plugin_popup_menu.h"

#include "ui/widgets/menu/menu_action.h"
#include "ui/widgets/popup_menu.h"
#include "styles/style_menu_icons.h"
#include "styles/style_plugin_management.h"

#include <map>

namespace Ovygram {
namespace {

class NamedAction final : public Ui::Menu::Action {
public:
	NamedAction(
		not_null<Ui::PopupMenu*> menu,
		QString id,
		const QString &text,
		Fn<void()> activate,
		const style::icon *icon)
	: Ui::Menu::Action(menu->menu(), menu->st().menu, text, [this] {
		if (const auto call = this->activate) {
			call();
		}
	}, icon, icon)
	, id(std::move(id))
	, icon(icon)
	, activate(std::move(activate)) {
	}

	const QString id;
	const style::icon *const icon;
	Fn<void()> activate;
};

int FindAction(not_null<Ui::PopupMenu*> menu, const QString &id) {
	const auto &actions = menu->items();
	for (auto i = 0; i != actions.size(); ++i) {
		const auto named = dynamic_cast<NamedAction*>(actions[i].get());
		if (named && named->id == id) return i;
	}
	return -1;
}

void TrimSeparators(not_null<Ui::PopupMenu*> menu) {
	const auto &actions = menu->items();
	for (auto i = int(actions.size()) - 1; i >= 0; --i) {
		if (actions[i]->isSeparator() && (i == 0
			|| i + 1 == actions.size()
			|| actions[i - 1]->isSeparator())) {
			menu->removeAction(i);
		}
	}
}

void InsertRow(not_null<Ui::PopupMenu*> menu, int index, PluginPopupMenuRow row) {
	const auto interactive = row.activate || !row.submenu.empty();
	const auto icon = interactive ? &st::menuIconCustomize : nullptr;
	auto item = base::make_unique_q<Ui::Menu::Action>(
		menu->menu(),
		(interactive ? menu->st().menu : st::pluginMessageMenuInfo),
		row.text,
		std::move(row.activate),
		icon,
		icon);
	item->setEnabled(interactive);
	const auto action = menu->insertAction(index, std::move(item));
	if (row.ready) row.ready(action);
	if (!row.submenu.empty()) {
		const auto submenu = menu->ensureSubmenu(action, menu->st());
		for (auto &[text, activate] : row.submenu) {
			submenu->addAction(text, std::move(activate), &st::menuIconCustomize);
		}
	}
}

} // namespace

void AddNamedPopupMenuAction(
		not_null<Ui::PopupMenu*> menu,
		const QString &id,
		const QString &text,
		Fn<void()> activate,
		const style::icon *icon) {
	menu->addAction(base::make_unique_q<NamedAction>(
		menu, id, text, std::move(activate), icon));
}

void ApplyPluginPopupMenuRules(
		not_null<Ui::PopupMenu*> menu,
		std::vector<PluginPopupMenuRow> rows,
		std::vector<PluginPopupMenuEdit> edits) {
	auto removed = false;
	for (auto &edit : edits) {
		const auto index = FindAction(menu, edit.action);
		if (index < 0) continue;
		if (edit.hide) {
			menu->removeAction(index);
			removed = true;
			continue;
		}
		const auto action = static_cast<NamedAction*>(menu->items()[index].get());
		if (!edit.text.isEmpty()) action->setText(edit.text);
		if (edit.activate) action->activate = std::move(edit.activate);
		const auto anchor = FindAction(menu, edit.anchor.action);
		if (anchor < 0 || anchor == index) continue;
		const auto target = anchor - (index < anchor ? 1 : 0) + (edit.anchor.after ? 1 : 0);
		if (target == index) continue;
		auto moved = base::make_unique_q<NamedAction>(
			menu, action->id, action->text(), std::move(action->activate), action->icon);
		menu->removeAction(index);
		menu->insertAction(target, std::move(moved));
		removed = true;
	}
	if (removed) TrimSeparators(menu);

	auto afterCounts = std::map<QString, int>();
	auto appended = false;
	for (auto &row : rows) {
		auto placement = row.anchor;
		auto anchor = FindAction(menu, placement.action);
		if (anchor < 0 && !row.fallback.action.isEmpty()) {
			placement = row.fallback;
			anchor = FindAction(menu, placement.action);
			if (anchor < 0) {
				placement = { u"forward"_q, true };
				anchor = FindAction(menu, placement.action);
			}
		}
		if (anchor >= 0) {
			const auto offset = placement.after ? ++afterCounts[placement.action] : 0;
			InsertRow(menu, anchor + offset, std::move(row));
		} else {
			if (!appended && !menu->empty() && !menu->items().back()->isSeparator()) {
				menu->addSeparator();
			}
			appended = true;
			InsertRow(menu, int(menu->items().size()), std::move(row));
		}
	}
}

} // namespace Ovygram
