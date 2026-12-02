#include "ovygram/stacked_drafts_view.h"

#include "base/flat_map.h"
#include "ovygram/i18n_rpl.h"
#include "ui/ui_utility.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/popup_menu.h"
#include "ui/widgets/scroll_area.h"
#include "ui/effects/animations.h"
#include "ui/wrap/vertical_layout.h"
#include "styles/style_basic.h"
#include "styles/style_plugin_management.h"
#include "styles/style_widgets.h"

#include <QtWidgets/QApplication>

namespace Ovygram {

void AddStackedDraftMenuItem(not_null<Ui::PopupMenu*> menu, Fn<void()> add) {
	menu->addAction(Tr(u"Add draft", u"Добавить черновик"), std::move(add));
}

QMargins FloatingComposerMargins(int width) {
	const auto side = std::max(style::ConvertScale(14),
		(width - style::ConvertScale(920)) / 2);
	return QMargins(side, 0, side, style::ConvertScale(13));
}

void PaintFloatingComposer(QPainter &p, const QRect &bounds, QColor background) {
	if (bounds.isEmpty()) {
		return;
	}
	p.save();
	p.setRenderHint(QPainter::Antialiasing);
	const auto strokeWidth = st::lineWidth;
	const auto border = QRectF(bounds).adjusted(strokeWidth / 2.,
		strokeWidth / 2., -strokeWidth / 2., -strokeWidth / 2.);
	const auto radius = std::min<double>(style::ConvertScale(28),
		std::min(border.width(), border.height()) / 2.);
	auto stroke = st::windowSubTextFg->c;
	stroke.setAlphaF(0.24);
	p.setPen(QPen(stroke, strokeWidth));
	p.setBrush(background);
	p.drawRoundedRect(border, radius, radius);
	p.restore();
}

class StackedDraftsView::Row final : public Ui::RpWidget {
public:
	Row(QWidget *parent, const Style &style, const Actions &actions,
		quint64 id, const TextWithTags &text)
	: RpWidget(parent)
	, field(Ui::CreateChild<Ui::InputField>(this, *style.field,
		Ui::InputField::Mode::MultiLine,
		TrValue(u"Write a message…"_q, u"Написать сообщение…"_q), text))
	, _style(style)
	, _send(style.createSend(this))
	, _discard(Ui::CreateChild<Ui::IconButton>(this, *_style.close))
	, _clear(Ui::CreateChild<Ui::IconButton>(this, *_style.close))
	, _name(Ui::CreateChild<Ui::FlatLabel>(this, st::ovygramDraftReplyName))
	, _preview(Ui::CreateChild<Ui::FlatLabel>(this, st::ovygramDraftReplyText)) {
		setObjectName(u"compose.stackedDraft"_q);
		_send->setAccessibleName(Tr(u"Send draft", u"Отправить черновик"));
		_discard->setAccessibleName(Tr(u"Delete draft", u"Удалить черновик"));
		_clear->setAccessibleName(Tr(u"Remove reply", u"Убрать ответ"));
		if (actions.initField) actions.initField(field);
		if (actions.initSend) actions.initSend(id, _send);
		const auto send = [=, this] {
			if (!field->getTextWithAppliedMarkdown().text.trimmed().isEmpty()) {
				actions.send(id);
			}
		};
		_send->setClickedCallback(send);
		_discard->setClickedCallback([=] { actions.discard(id); });
		_clear->setClickedCallback([=] { actions.clearReply(id); });
		field->submits() | rpl::on_next(send, lifetime());
		field->changes() | rpl::on_next([=, this] {
			const auto &value = field->getTextWithTags();
			_send->setDisabled(value.text.trimmed().isEmpty());
			actions.changed(id, value);
		}, lifetime());
		field->heightValue() | rpl::skip(1) | rpl::on_next([this] {
			if (!_resizing) resizeToWidth(width(), true);
		}, lifetime());
		_send->setDisabled(text.text.trimmed().isEmpty());
		setReply({});
		paintOn([this](QPainter &p) {
			PaintFloatingComposer(p, rect(), st::historyComposeAreaBg->c);
			if (_hasReply) {
				auto background = st::windowActiveTextFg->c;
				background.setAlphaF(0.10);
				p.fillRect(myrtlrect(_replyBounds), background);
				const auto accent = QRect(_replyBounds.topLeft(),
					QSize(st::lineWidth * 2, _replyBounds.height()));
				p.fillRect(myrtlrect(accent), st::windowActiveTextFg->c);
			}
		});
	}

	void setReply(const DraftReplyPreview &reply) {
		_hasReply = !reply.name.isEmpty() || !reply.text.isEmpty();
		_name->setText(reply.name);
		_preview->setText(reply.text);
		_name->setVisible(_hasReply);
		_preview->setVisible(_hasReply);
		_clear->setVisible(_hasReply);
		resizeToWidth(width(), true);
		update();
	}

	const not_null<Ui::InputField*> field;

protected:
	int resizeGetHeight(int width) override {
		_resizing = true;
		const auto inset = _style.sendPadding;
		const auto left = _discard->width() + inset;
		auto header = 0;
		if (_hasReply) {
			const auto padding = style::ConvertScale(7);
			const auto available = std::max(1, width - left - _clear->width() - inset);
			_name->resizeToWidth(available);
			_preview->resizeToWidth(available);
			const auto nameTop = inset + padding;
			const auto textTop = nameTop + _name->height() + style::ConvertScale(2);
			header = textTop + _preview->height() + padding;
			_replyBounds = QRect(left - padding, inset,
				available + 2 * padding, header - inset);
			_name->moveToLeft(left, nameTop, width);
			_preview->moveToLeft(left, textTop, width);
			_clear->moveToRight(0, inset, width);
		}
		field->resizeToWidth(std::max(1, width - left - _send->width() - inset));
		const auto height = header + field->height() + 2 * inset;
		field->moveToLeft(left, header + inset, width);
		_discard->moveToLeft(0, height - _discard->height(), width);
		_send->moveToRight(inset, height - _send->height(), width);
		_resizing = false;
		return height;
	}

private:
	const Style &_style;
	const not_null<Ui::AbstractButton*> _send;
	const not_null<Ui::IconButton*> _discard;
	const not_null<Ui::IconButton*> _clear;
	const not_null<Ui::FlatLabel*> _name;
	const not_null<Ui::FlatLabel*> _preview;
	QRect _replyBounds;
	bool _hasReply = false;
	bool _resizing = false;
};

class StackedDraftsView::Reveal final : public Ui::RpWidget {
public:
	Reveal(QWidget *parent, object_ptr<Row> &&child)
	: RpWidget(parent)
	, row(child.data()) {
		row->setParent(this);
		row->show();
		child.release();
		row->heightValue() | rpl::skip(1) | rpl::on_next([this] {
			if (!_resizing) updateHeight();
		}, lifetime());
	}

	void start(int initialHeight, anim::type animated) {
		if (animated == anim::type::instant) return;
		const auto from = std::clamp(initialHeight / double(fullHeight()), 0., 1.);
		animate(from);
	}

	void dismiss() {
		const auto from = _animation.value(_target);
		row->setEnabled(false);
		_target = 0.;
		animate(from);
	}

	const not_null<Row*> row;

protected:
	int resizeGetHeight(int width) override {
		_resizing = true;
		row->resizeToWidth(width);
		_resizing = false;
		return placeRow();
	}

private:
	void animate(double from) {
		_animation.start([this] {
			updateHeight();
			if (!_animation.animating() && !_target) deleteLater();
		}, from, _target, st::slideWrapDuration, anim::easeOutCubic);
		updateHeight();
		if (!_animation.animating() && !_target) deleteLater();
	}

	int placeRow() {
		const auto total = fullHeight();
		const auto visible = anim::interpolate(0, total, _animation.value(_target));
		row->move(0, visible - total);
		return visible;
	}

	int fullHeight() const {
		return row->height() + style::ConvertScale(10);
	}

	void updateHeight() {
		resize(width(), placeRow());
	}

	Ui::Animations::Simple _animation;
	double _target = 1.;
	bool _resizing = false;
};

StackedDraftsView::StackedDraftsView(QWidget *parent, Style style, Actions actions)
: RpWidget(parent)
, _style(std::move(style))
, _actions(std::move(actions))
, _scroll(Ui::CreateChild<Ui::ScrollArea>(this, st::defaultScrollArea))
, _layout(_scroll->setOwnedWidget(object_ptr<Ui::VerticalLayout>(_scroll)).data()) {
	resize(width(), 0);
	_layout->heightValue() | rpl::skip(1) | rpl::on_next([this] { updateSize(); }, lifetime());
}

StackedDraftsView::~StackedDraftsView() {
	disconnect(qApp, nullptr, this, nullptr);
}

void StackedDraftsView::add(quint64 id, const TextWithTags &text,
		const DraftReplyPreview &reply, anim::type animated, int initialHeight) {
	if (_rows.contains(id)) return;
	auto child = object_ptr<Row>(_layout, _style, _actions, id, text);
	const auto row = child.data();
	row->setReply(reply);
	auto slide = object_ptr<Reveal>(_layout, std::move(child));
	const auto wrap = slide.data();
	wrap->resizeToWidth(width());
	wrap->start(initialHeight, animated);
	_rows.emplace(id, wrap);
	_layout->add(std::move(slide));
	if (animated == anim::type::normal) {
		_scroll->scrollToY(_scroll->scrollTopMax());
	}
}

void StackedDraftsView::remove(quint64 id) {
	const auto it = _rows.find(id);
	if (it == end(_rows)) return;
	const auto wrap = it->second;
	_rows.erase(it);
	if (_lastFocused == id) _lastFocused = 0;
	wrap->dismiss();
}

void StackedDraftsView::reset() {
	_rows.clear();
	_lastFocused = 0;
	_layout->clear();
}

void StackedDraftsView::setReply(quint64 id, const DraftReplyPreview &reply) {
	if (const auto it = _rows.find(id); it != end(_rows)) {
		it->second->row->setReply(reply);
	}
}

void StackedDraftsView::setHeightLimit(int limit) {
	limit = std::max(0, limit);
	if (_limit == limit) return;
	_limit = limit;
	updateSize();
}

void StackedDraftsView::trackPrimary(not_null<Ui::InputField*> field) {
	connect(qApp, &QApplication::focusChanged, this, [=, this](QWidget *, QWidget *now) {
		if (!now) return;
		if (now == field || field->isAncestorOf(now)) {
			_lastFocused = 0;
			return;
		}
		for (const auto &[id, wrap] : _rows) {
			const auto input = wrap->row->field;
			if (now == input || input->isAncestorOf(now)) {
				_lastFocused = id;
				return;
			}
		}
	});
}

quint64 StackedDraftsView::focusedDraft() const {
	return isVisible() ? _lastFocused : 0;
}

Ui::InputField *StackedDraftsView::field(quint64 id) const {
	const auto it = _rows.find(id);
	return (it != end(_rows)) ? it->second->row->field.get() : nullptr;
}

int StackedDraftsView::resizeGetHeight(int width) {
	_resizing = true;
	_layout->resizeToWidth(width);
	_resizing = false;
	return std::min(_limit, _layout->height());
}

void StackedDraftsView::resizeEvent(QResizeEvent *event) {
	RpWidget::resizeEvent(event);
	const auto atEnd = _scroll->scrollTop() >= _scroll->scrollTopMax();
	_scroll->setGeometry(rect());
	if (atEnd) _scroll->scrollToY(_scroll->scrollTopMax());
}

void StackedDraftsView::updateSize() {
	if (!_resizing) {
		resize(width(), std::min(_limit, _layout->height()));
	}
}

} // namespace Ovygram
