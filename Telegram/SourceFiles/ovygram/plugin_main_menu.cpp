#include "ovygram/plugin_main_menu.h"

#include "ovygram/i18n_rpl.h"
#include "ui/painter.h"
#include "ui/widgets/buttons.h"
#include "ui/wrap/slide_wrap.h"
#include "ui/wrap/vertical_layout.h"
#include "styles/style_menu_icons.h"
#include "styles/style_plugin_management.h"

#include <QtGui/QKeyEvent>

namespace Ovygram {
namespace {

class MenuButton : public Ui::SettingsButton {
public:
	MenuButton(
		QWidget *parent,
		rpl::producer<QString> text,
		const style::SettingsButton &style)
	: SettingsButton(parent, std::move(text), style) {
		setAllowTextLines();
		setFocusPolicy(Qt::TabFocus);
	}

protected:
	void keyReleaseEvent(QKeyEvent *e) override {
		const auto key = e->key();
		if (!e->isAutoRepeat() && isDown() && isOver()
			&& (key == Qt::Key_Space || key == Qt::Key_Return || key == Qt::Key_Enter)) {
			// Releasing the pressed state while hovered already invokes the action.
			e->accept();
			setDown(false, StateChangeSource::ByPress, e->modifiers(), Qt::LeftButton);
			return;
		}
		SettingsButton::keyReleaseEvent(e);
	}
};

class GroupButton final : public MenuButton {
public:
	explicit GroupButton(QWidget *parent)
	: MenuButton(parent, TrValue(u"Plugins"_q, u"Плагины"_q), st::pluginMainMenuGroup) {
	}

	void setExpanded(bool expanded) {
		if (_expanded == expanded) return;
		_expanded = expanded;
		accessibilityDescriptionChanged();
		update();
	}

	QString accessibilityDescription() override {
		return _expanded
			? Tr(u"Expanded", u"Развёрнуто")
			: Tr(u"Collapsed", u"Свёрнуто");
	}

protected:
	void paintEvent(QPaintEvent *e) override {
		MenuButton::paintEvent(e);
		auto p = QPainter(this);
		const auto &icon = st::menuIconCustomize;
		icon.paint(p, st().iconLeft, (height() - icon.height()) / 2, width());

		const auto &arrow = st::settingsPluginLinkArrow;
		const auto inset = st::pluginMainMenuArrowInset;
		const auto center = style::RightToLeft() ? inset : width() - inset;
		const auto quality = PainterHighQualityEnabler(p);
		p.translate(center, height() / 2.);
		p.rotate(_expanded ? -90. : 90.);
		arrow.paint(p, -arrow.width() / 2, -arrow.height() / 2, 0);
	}

private:
	bool _expanded = false;
};

} // namespace

void AddPluginMainMenuGroup(
		not_null<Ui::VerticalLayout*> menu,
		std::vector<PluginMainMenuAction> actions) {
	if (actions.empty()) return;

	const auto header = menu->add(object_ptr<GroupButton>(menu));
	const auto wrap = menu->add(object_ptr<Ui::SlideWrap<Ui::VerticalLayout>>(
		menu,
		object_ptr<Ui::VerticalLayout>(menu)));
	const auto rows = wrap->entity();
	for (auto &action : actions) {
		rows->add(object_ptr<MenuButton>(
			rows,
			rpl::single(std::move(action.text)),
			st::pluginMainMenuItem))->setClickedCallback(std::move(action.activate));
	}
	wrap->hide(anim::type::instant);
	wrap->toggledValue() | rpl::on_next([=](bool expanded) {
		header->setExpanded(expanded);
	}, header->lifetime());
	header->setClickedCallback([=] {
		wrap->toggle(!wrap->toggled(), anim::type::normal);
	});
}

} // namespace Ovygram
