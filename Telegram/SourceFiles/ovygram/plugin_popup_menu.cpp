#include "ovygram/plugin_popup_menu.h"

#include "ui/widgets/menu/menu_action.h"
#include "ui/widgets/popup_menu.h"
#include "styles/style_menu_icons.h"
#include "styles/style_plugin_management.h"

#include <QtGui/QAction>
#include <QtWidgets/QMenu>

#include <map>

namespace Ovygram {
namespace {

class NamedAction final : public QAction {
public:
	NamedAction(QWidget *parent, QString id, const QString &text,
		Fn<void()> activate, const style::icon *icon)
	: QAction(text, parent)
	, id(std::move(id))
	, icon(icon)
	, activate(std::move(activate)) {
		connect(this, &QAction::triggered, this, [this] {
			const auto call = this->activate;
			if (call) call();
		}, Qt::QueuedConnection);
	}

	const QString id;
	const style::icon *const icon;
	Fn<void()> activate;
};

int FindAction(not_null<Ui::PopupMenu*> menu, const QString &id) {
	const auto &actions = menu->actions();
	for (auto i = 0; i != actions.size(); ++i) {
		const auto named = dynamic_cast<NamedAction*>(actions[i].get());
		if (named && named->id == id) return i;
	}
	return -1;
}

void RemoveAction(not_null<Ui::PopupMenu*> menu, int index) {
	menu->removeAction(index);
	const auto &actions = menu->actions();
	// Menu::removeAction leaves the surviving widgets' indices unchanged.
	for (auto i = index; i != actions.size(); ++i) {
		menu->menu()->itemForAction(actions[i])->setIndex(i);
	}
}

void TrimSeparators(not_null<Ui::PopupMenu*> menu) {
	const auto &actions = menu->actions();
	for (auto i = int(actions.size()) - 1; i >= 0; --i) {
		if (actions[i]->isSeparator() && (i == 0
			|| i + 1 == actions.size()
			|| actions[i - 1]->isSeparator())) {
			RemoveAction(menu, i);
		}
	}
}

void InsertRow(not_null<Ui::PopupMenu*> menu, int index, PluginPopupMenuRow row) {
	const auto owner = menu->menu();
	const auto interactive = row.activate || !row.submenu.empty();
	const auto action = row.activate
		? Ui::Menu::CreateAction(owner, row.text, std::move(row.activate)).get()
		: new QAction(row.text, owner.get());
	action->setEnabled(interactive);
	if (!row.submenu.empty()) action->setMenu(new QMenu(owner.get()));
	const auto icon = interactive ? &st::menuIconCustomize : nullptr;
	menu->insertAction(index, base::make_unique_q<Ui::Menu::Action>(
		owner,
		(interactive ? menu->st().menu : st::pluginMessageMenuInfo),
		action,
		icon,
		icon));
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
	const auto owner = menu->menu();
	const auto action = new NamedAction(owner.get(), id, text, std::move(activate), icon);
	menu->addAction(base::make_unique_q<Ui::Menu::Action>(
		owner, menu->st().menu, action, icon, icon));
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
			RemoveAction(menu, index);
			removed = true;
			continue;
		}
		const auto action = static_cast<NamedAction*>(menu->actions()[index].get());
		if (!edit.text.isEmpty()) action->setText(edit.text);
		if (edit.activate) action->activate = std::move(edit.activate);
		const auto anchor = FindAction(menu, edit.anchor.action);
		if (anchor < 0 || anchor == index) continue;
		const auto target = anchor - (index < anchor ? 1 : 0) + (edit.anchor.after ? 1 : 0);
		if (target == index) continue;
		// Keep the original QAction and its native callback while rebuilding the row.
		action->setParent(menu.get());
		RemoveAction(menu, index);
		const auto owner = menu->menu();
		action->setParent(owner.get());
		menu->insertAction(target, base::make_unique_q<Ui::Menu::Action>(
			owner, menu->st().menu, action, action->icon, action->icon));
		removed = true;
	}
	if (removed) TrimSeparators(menu);

	auto afterCounts = std::map<QString, int>();
	auto appended = false;
	for (auto &row : rows) {
		const auto anchor = FindAction(menu, row.anchor.action);
		if (anchor >= 0) {
			const auto offset = row.anchor.after ? ++afterCounts[row.anchor.action] : 0;
			InsertRow(menu, anchor + offset, std::move(row));
		} else {
			if (!appended && !menu->empty() && !menu->actions().back()->isSeparator()) {
				menu->addSeparator();
			}
			appended = true;
			InsertRow(menu, int(menu->actions().size()), std::move(row));
		}
	}
}

} // namespace Ovygram
