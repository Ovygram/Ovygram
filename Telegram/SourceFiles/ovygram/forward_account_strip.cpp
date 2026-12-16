#include "ovygram/forward_account_strip.h"

#include "ovygram/i18n.h"
#include "styles/style_layers.h"
#include "styles/style_plugin_management.h"
#include "ui/effects/animations.h"
#include "ui/painter.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/tooltip.h"

#include <QtGui/QPainterPath>
#include <QtGui/QWheelEvent>

#include <algorithm>
#include <cmath>

namespace Ovygram {

class ForwardAccountStrip::AvatarButton final
	: public Ui::AbstractButton
	, public Ui::AbstractTooltipShower {
public:
	AvatarButton(
		not_null<ForwardAccountStrip*> parent,
		const ForwardAccountOption &option,
		bool selected)
	: AbstractButton(parent)
	, _strip(parent)
	, _option(option)
	, _selected(selected)
	, _selectedProgress(selected ? 1. : 0.) {
		resize(st::forwardAccountItemSize, st::forwardAccountItemSize);
		setPointerCursor(true);
		setAccessibleName(_option.name);
	}

	[[nodiscard]] uint64 accountId() const {
		return _option.id;
	}

	void setSelected(bool selected, bool animated) {
		if (_selected == selected) {
			return;
		}
		_selected = selected;
		const auto target = selected ? 1. : 0.;
		if (animated && !anim::Disabled()) {
			_selectedAnimation.start(
				[=, this] {
					_selectedProgress = _selectedAnimation.value(target);
					update();
				},
				_selectedProgress,
				target,
				st::forwardAccountRingDuration);
		} else {
			_selectedAnimation.stop();
			_selectedProgress = target;
			update();
		}
	}

	QString tooltipText() const override {
		auto lines = QStringList();
		if (!_option.username.isEmpty()) {
			lines.push_back(_option.name + u" (@"_q + _option.username + u")"_q);
		} else {
			lines.push_back(_option.name);
		}
		if (_option.isSource) {
			lines.push_back(Tr(u"Current account", u"Текущий аккаунт"));
		} else {
			lines.push_back(Tr(
				u"Forward from this account",
				u"Переслать с этого аккаунта"));
		}
		return lines.join(u'\n');
	}

	QPoint tooltipPos() const override {
		return mapToGlobal(QPoint(width() / 2, height()));
	}

	bool tooltipWindowActive() const override {
		return isVisible() && window() && window()->isActiveWindow();
	}

protected:
	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		auto hq = PainterHighQualityEnabler(p);

		const auto itemSize = st::forwardAccountItemSize;
		const auto avatarSize = st::forwardAccountAvatarSize;
		const auto avatarOffset = (itemSize - avatarSize) / 2;

		const auto selected = _selectedProgress;
		const auto hovered = isOver() ? 1. : 0.;

		if (selected > 0.01) {
			const auto ringWidth = float64(st::forwardAccountAvatarRing);
			const auto inset = ringWidth / 2.;
			auto ringColor = st::windowActiveTextFg->c;
			ringColor.setAlphaF(ringColor.alphaF() * selected);
			auto pen = QPen(ringColor, ringWidth);
			p.setPen(pen);
			p.setBrush(Qt::NoBrush);
			p.drawEllipse(QRectF(
				inset,
				inset,
				itemSize - ringWidth,
				itemSize - ringWidth));
		} else if (hovered > 0.01) {
			const auto ringWidth = float64(st::forwardAccountAvatarRing);
			const auto inset = ringWidth / 2.;
			auto hoverColor = st::windowSubTextFg->c;
			hoverColor.setAlphaF(hoverColor.alphaF() * 0.35 * hovered);
			p.setPen(QPen(hoverColor, ringWidth));
			p.setBrush(Qt::NoBrush);
			p.drawEllipse(QRectF(
				inset,
				inset,
				itemSize - ringWidth,
				itemSize - ringWidth));
		}

		if (selected > 0.01) {
			const auto gapOuter = avatarOffset - st::forwardAccountAvatarGap;
			const auto gapSize = itemSize - 2 * gapOuter;
			p.setPen(Qt::NoPen);
			p.setBrush(_strip->backgroundColor());
			p.drawEllipse(QRectF(gapOuter, gapOuter, gapSize, gapSize));
		}

		p.save();
		auto clip = QPainterPath();
		clip.addEllipse(QRectF(avatarOffset, avatarOffset, avatarSize, avatarSize));
		p.setClipPath(clip);
		if (_option.paintAvatar) {
			_option.paintAvatar(
				p,
				avatarOffset,
				avatarOffset,
				width(),
				avatarSize);
		}
		p.restore();
	}

	void onStateChanged(State was, StateChangeSource source) override {
		if (isOver() && !(was & StateFlag::Over)) {
			Ui::Tooltip::Show(350, this);
		} else if (!isOver() && (was & StateFlag::Over)) {
			Ui::Tooltip::Hide();
		}
		update();
	}

private:
	not_null<ForwardAccountStrip*> _strip;
	ForwardAccountOption _option;
	bool _selected = false;
	float64 _selectedProgress = 0.;
	Ui::Animations::Simple _selectedAnimation;

};

ForwardAccountStrip::ForwardAccountStrip(
	QWidget *parent,
	std::vector<ForwardAccountOption> accounts,
	uint64 selectedId,
	Fn<void(uint64)> onSelect,
	const style::color *bgOverride)
: RpWidget(parent)
, _accounts(std::move(accounts))
, _selectedId(selectedId)
, _onSelect(std::move(onSelect))
, _bgOverride(bgOverride) {
	if (!_accounts.empty() && !selectedOption()) {
		_selectedId = _accounts.front().id;
	}
	_buttons.reserve(_accounts.size());
	for (const auto &option : _accounts) {
		const auto id = option.id;
		const auto button = Ui::CreateChild<AvatarButton>(
			this,
			option,
			id == _selectedId);
		button->setClickedCallback([=, this] {
			if (_selectedId == id) {
				return;
			}
			setSelectedId(id);
			if (_onSelect) {
				_onSelect(id);
			}
		});
		button->show();
		_buttons.push_back(button);
	}
	setAccessibleName(Tr(u"Sending account", u"Аккаунт отправителя"));
}

ForwardAccountStrip::~ForwardAccountStrip() {
	Ui::Tooltip::Hide();
}

void ForwardAccountStrip::setSelectedId(uint64 id) {
	if (_selectedId == id) {
		return;
	}
	_selectedId = id;
	_needsEnsureSelected = true;
	for (const auto button : _buttons) {
		button->setSelected(button->accountId() == _selectedId, true);
	}
	if (avatarsViewportWidth() > 0) {
		_needsEnsureSelected = false;
		ensureSelectedVisible();
	}
	update();
}

void ForwardAccountStrip::updateAvatars() {
	for (const auto button : _buttons) {
		button->update();
	}
}

int ForwardAccountStrip::resizeGetHeight(int newWidth) {
	return st::forwardAccountStripHeight;
}

void ForwardAccountStrip::resizeEvent(QResizeEvent *e) {
	RpWidget::resizeEvent(e);
	if ((_needsEnsureSelected || e->oldSize().width() != e->size().width())
		&& avatarsViewportWidth() > 0) {
		_needsEnsureSelected = false;
		ensureSelectedVisible();
		return;
	}
	_scrollLeft = std::clamp(_scrollLeft, 0, maxScrollLeft());
	layoutItems();
}

int ForwardAccountStrip::avatarsTotalWidth() const {
	if (_buttons.empty()) {
		return 0;
	}
	const auto count = int(_buttons.size());
	return count * st::forwardAccountItemSize
		+ (count - 1) * st::forwardAccountItemSkip;
}

int ForwardAccountStrip::reservedLabelWidth() const {
	const auto padding = st::forwardAccountStripPadding;
	const auto available = std::max(0, width() - padding.left() - padding.right());
	const auto minNeeded = st::forwardAccountItemSize
		+ st::forwardAccountLabelSkip
		+ st::forwardAccountLabelMinWidth;
	if (available < minNeeded || !selectedOption()) {
		return 0;
	}
	const auto totalAvatars = avatarsTotalWidth();
	if (totalAvatars + st::forwardAccountLabelSkip + st::forwardAccountLabelMinWidth
		<= available) {
		return available - totalAvatars - st::forwardAccountLabelSkip;
	}
	const auto maxReserve = std::min(
		available - st::forwardAccountItemSize - st::forwardAccountLabelSkip,
		std::max(st::forwardAccountLabelMinWidth, available / 3));
	return std::max(0, maxReserve);
}

int ForwardAccountStrip::avatarsViewportWidth() const {
	const auto padding = st::forwardAccountStripPadding;
	const auto available = std::max(0, width() - padding.left() - padding.right());
	const auto labelWidth = reservedLabelWidth();
	if (labelWidth > 0) {
		return std::max(0, available - labelWidth - st::forwardAccountLabelSkip);
	}
	return available;
}

int ForwardAccountStrip::maxScrollLeft() const {
	return std::max(0, avatarsTotalWidth() - avatarsViewportWidth());
}

QColor ForwardAccountStrip::backgroundColor() const {
	return _bgOverride ? (*_bgOverride)->c : st::boxBg->c;
}

const ForwardAccountOption *ForwardAccountStrip::selectedOption() const {
	for (const auto &option : _accounts) {
		if (option.id == _selectedId) {
			return &option;
		}
	}
	return nullptr;
}

void ForwardAccountStrip::ensureSelectedVisible() {
	const auto maxScroll = maxScrollLeft();
	if (maxScroll <= 0) {
		_scrollLeft = 0;
		layoutItems();
		return;
	}
	const auto step = st::forwardAccountItemSize + st::forwardAccountItemSkip;
	const auto viewport = avatarsViewportWidth();
	for (auto i = 0; i != int(_buttons.size()); ++i) {
		if (_buttons[i]->accountId() == _selectedId) {
			const auto left = i * step;
			const auto right = left + st::forwardAccountItemSize;
			if (left < _scrollLeft) {
				_scrollLeft = left;
			} else if (right > _scrollLeft + viewport) {
				_scrollLeft = right - viewport;
			}
			_scrollLeft = std::clamp(_scrollLeft, 0, maxScroll);
			layoutItems();
			return;
		}
	}
}

void ForwardAccountStrip::layoutItems() {
	const auto padding = st::forwardAccountStripPadding;
	const auto itemSize = st::forwardAccountItemSize;
	const auto step = itemSize + st::forwardAccountItemSkip;
	const auto top = (height() - itemSize) / 2;
	const auto viewportLeft = padding.left();
	const auto viewportRight = viewportLeft + avatarsViewportWidth();
	const auto clipsToViewport = (maxScrollLeft() > 0);

	for (auto i = 0; i != int(_buttons.size()); ++i) {
		const auto left = viewportLeft + i * step - _scrollLeft;
		const auto button = _buttons[i];
		button->moveToLeft(left, top);
		const auto visible = clipsToViewport
			? ((left >= viewportLeft) && (left + itemSize <= viewportRight))
			: ((left + itemSize > viewportLeft) && (left < viewportRight));
		button->setVisible(visible);
	}
}

void ForwardAccountStrip::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	p.fillRect(e->rect(), backgroundColor());

	const auto padding = st::forwardAccountStripPadding;
	const auto labelWidth = reservedLabelWidth();
	if (labelWidth >= st::forwardAccountLabelMinWidth) {
		if (const auto selected = selectedOption()) {
			const auto labelLeft = width() - padding.right() - labelWidth;
			p.setFont(st::forwardAccountLabelFont);
			p.setPen(selected->isSource
				? st::windowSubTextFg
				: st::windowActiveTextFg);
			const auto text = Tr(u"From: %1", u"От: %1").arg(selected->name);
			const auto metrics = QFontMetrics(st::forwardAccountLabelFont);
			const auto elided = metrics.elidedText(
				text,
				Qt::ElideRight,
				labelWidth);
			p.drawText(
				QRect(labelLeft, 0, labelWidth, height() - st::lineWidth),
				Qt::AlignRight | Qt::AlignVCenter,
				elided);
		}
	}

	p.fillRect(
		0,
		height() - st::lineWidth,
		width(),
		st::lineWidth,
		st::shadowFg);
}

void ForwardAccountStrip::wheelEvent(QWheelEvent *e) {
	const auto maxScroll = maxScrollLeft();
	if (maxScroll <= 0) {
		RpWidget::wheelEvent(e);
		return;
	}
	const auto delta = e->angleDelta().x()
		? e->angleDelta().x()
		: e->angleDelta().y();
	if (!delta) {
		RpWidget::wheelEvent(e);
		return;
	}
	const auto next = std::clamp(_scrollLeft - delta / 2, 0, maxScroll);
	if (next != _scrollLeft) {
		_scrollLeft = next;
		layoutItems();
		update();
		e->accept();
	}
}

} // namespace Ovygram
