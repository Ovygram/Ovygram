#include "ovygram/plugin_ui_tree.h"

#include "ovygram/i18n.h"
#include "ovygram/plugin_paint.h"
#include "ovygram/plugin_trust_badge.h"
#include "ui/effects/animations.h"
#include "ui/effects/ripple_animation.h"
#include "ui/layers/box_layer_widget.h"
#include "ui/layers/generic_box.h"
#include "ui/painter.h"
#include "ui/rp_widget.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/continuous_sliders.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/slide_wrap.h"
#include "ui/wrap/vertical_layout.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_plugin_management.h"
#include "styles/style_widgets.h"

#if !defined(OVYGRAM_UI_PREVIEW)
#include "webview/webview_data_stream_memory.h"
#include "webview/webview_embed.h"
#include "webview/webview_interface.h"
#endif

#include <rpl/event_stream.h>

#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QRegularExpression>
#include <QtGui/QImage>
#include <QtGui/QMouseEvent>
#include <QtGui/QPaintEvent>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>

#include <algorithm>
#include <cmath>
#include <optional>
#include <stdexcept>
#include <string>
#include <tuple>
#include <vector>

namespace Ovygram {
namespace {

constexpr auto kMaximumDepth = 32;
constexpr auto kMaximumNodes = 2000;
constexpr auto kMaximumCanvasHeight = 4096;
constexpr auto kMaximumCanvasOps = 2000;
constexpr auto kMaximumWebViewBytes = 2 * 1024 * 1024;
constexpr auto kRowSkip = 8;
constexpr auto kColumnSkip = 6;

[[nodiscard]] int NaturalWidth(not_null<Ui::RpWidget*> widget);

[[nodiscard]] int TextSizeIndex(const QString &size) {
	if (size.isEmpty() || size == u"body"_q) return 0;
	if (size == u"caption"_q) return 1;
	if (size == u"subtitle"_q) return 2;
	if (size == u"title"_q) return 3;
	throw std::runtime_error("Text size must be caption, body, subtitle or title.");
}

// Derived FlatLabel style keyed by UI scale, alignment, size, bold and mono
// because FlatLabel keeps a reference to its style.
[[nodiscard]] const style::FlatLabel &LabelStyle(
		style::align align,
		const QString &size,
		bool bold,
		bool mono) {
	static auto styles = std::map<std::tuple<int, int, int, bool, bool>, style::FlatLabel>();
	const auto sizeIndex = TextSizeIndex(size);
	const auto &base = (sizeIndex == 1) ? st::settingsPluginTextCaption
		: (sizeIndex == 2) ? st::settingsPluginTextSubtitle
		: (sizeIndex == 3) ? st::settingsPluginTextTitle
		: st::boxLabel;
	const auto [entry, inserted] = styles.emplace(
		std::tuple(style::Scale(), int(align), sizeIndex, bold, mono),
		base);
	if (inserted) {
		entry->second.align = align;
		entry->second.minWidth = 1;
		if (bold) entry->second.style.font = entry->second.style.font->bold();
		if (mono) entry->second.style.font = entry->second.style.font->monospace();
		if (mono || sizeIndex != 0) {
			entry->second.style.lineHeight = std::max(
				entry->second.style.lineHeight,
				entry->second.style.font->height + style::ConvertScale(4));
		}
	}
	return entry->second;
}

[[nodiscard]] std::optional<QColor> ReadColor(const QJsonValue &value) {
	if (value.isUndefined() || value.isNull()) {
		return std::nullopt;
	}
	const auto text = value.toString();
	static const auto pattern = QRegularExpression(u"^#[0-9A-Fa-f]{6}$"_q);
	if (text.size() != 7 || !pattern.match(text).hasMatch()) {
		throw std::runtime_error("A plugin color must use #RRGGBB.");
	}
	return QColor(text);
}

[[nodiscard]] QColor WithAlpha(QColor color, int alpha) {
	color.setAlpha(std::clamp(alpha, 0, 255));
	return color;
}

[[nodiscard]] QColor WarningToneColor() {
	const auto dark = st::windowBg->c.lightnessF() < 0.5;
	return QColor::fromHslF(38. / 360., 0.72, dark ? 0.62 : 0.45);
}

class PaletteLabel final : public Ui::FlatLabel {
public:
	PaletteLabel(QWidget *parent, const QString &text, const style::FlatLabel &style)
	: FlatLabel(parent, text, style) {
		style::PaletteChanged() | rpl::on_next([this] { applyColor(); }, lifetime());
	}

	void setTone(QString tone) {
		_tone = std::move(tone);
		applyColor();
	}

	void setColor(std::optional<QColor> color) {
		_color = std::move(color);
		applyColor();
	}

private:
	void applyColor() {
		auto color = _color;
		if (!color) {
			if (_tone == u"muted"_q) color = st::settingsPluginLabelMuted->c;
			else if (_tone == u"accent"_q) color = st::settingsPluginLabelAccent->c;
			else if (_tone == u"positive"_q) color = PluginTrustColor(u"verified"_q);
			else if (_tone == u"attention"_q) color = st::settingsPluginLabelAttention->c;
		}
		setTextColorOverride(color);
	}

	QString _tone;
	std::optional<QColor> _color;
};

class StatusDot final : public Ui::RpWidget {
public:
	StatusDot(QWidget *parent, int size)
	: RpWidget(parent)
	, _size(style::ConvertScale(std::clamp(size, 4, 24))) {
		resize(_size, _size);
		setNaturalWidth(_size);
		style::PaletteChanged() | rpl::on_next([this] { update(); }, lifetime());
	}

	void setTone(QString tone) {
		_tone = std::move(tone);
		update();
	}

	void setColor(std::optional<QColor> color) {
		_color = std::move(color);
		update();
	}

protected:
	int resizeGetHeight(int) override {
		return _size;
	}

	void paintEvent(QPaintEvent *) override {
		auto p = QPainter(this);
		p.setRenderHint(QPainter::Antialiasing);
		p.setPen(Qt::NoPen);
		p.setBrush(resolvedColor());
		const auto x = (width() - _size) / 2.;
		const auto y = (height() - _size) / 2.;
		p.drawEllipse(QRectF(x, y, _size, _size));
	}

private:
	[[nodiscard]] QColor resolvedColor() const {
		if (_color) return *_color;
		if (_tone == u"positive"_q) return PluginTrustColor(u"verified"_q);
		if (_tone == u"accent"_q) return st::settingsPluginLabelAccent->c;
		if (_tone == u"attention"_q) return st::settingsPluginLabelAttention->c;
		if (_tone == u"warning"_q) return WarningToneColor();
		if (_tone == u"muted"_q) return st::settingsPluginLabelMuted->c;
		return st::windowFg->c;
	}

	const int _size;
	QString _tone = u"positive"_q;
	std::optional<QColor> _color;
};

[[nodiscard]] const style::RoundButton &ButtonStyle(const QString &variant) {
	if (variant == u"primary"_q) return st::settingsPluginPrimary;
	if (variant == u"chip"_q) {
		static auto styles = std::map<int, style::RoundButton>();
		const auto [entry, inserted] = styles.emplace(style::Scale(), st::settingsPluginLight);
		if (inserted) {
			auto &style = entry->second;
			style.height = st::settingsPluginChipHeight;
			style.width = st::settingsPluginChipWidth;
			style.textTop = std::max((style.height - style.style.font->height) / 2, 0);
			style.textBg = st::transparent;
			style.textFg = st::windowFg;
		}
		return entry->second;
	}
	if (variant == u"code"_q) {
		static auto styles = std::map<int, style::RoundButton>();
		const auto [entry, inserted] = styles.emplace(style::Scale(), st::settingsPluginLight);
		if (inserted) {
			auto &style = entry->second;
			style.style.font = style.style.font->monospace();
			style.height = st::settingsPluginCodeHeight;
			style.textTop = std::max((style.height - style.style.font->height) / 2, 0);
			style.textBg = st::transparent;
		}
		return entry->second;
	}
	return st::settingsPluginLight;
}

struct ButtonOverrides {
	std::optional<QColor> text;
	std::optional<QColor> background;
	std::optional<QColor> border;
	std::optional<QColor> hoverText;
	std::optional<QColor> hoverBackground;
	std::optional<QColor> ripple;
};

[[nodiscard]] ButtonOverrides ReadButtonOverrides(const QJsonValue &value) {
	if (value.isNull() || value.isUndefined()) {
		return {};
	}
	if (!value.isObject()) {
		throw std::runtime_error("Button colors must be an object.");
	}
	const auto colors = value.toObject();
	return {
		.text = ReadColor(colors.value(u"text"_q)),
		.background = ReadColor(colors.value(u"background"_q)),
		.border = ReadColor(colors.value(u"border"_q)),
		.hoverText = ReadColor(colors.value(u"hover_text"_q)),
		.hoverBackground = ReadColor(colors.value(u"hover_background"_q)),
		.ripple = ReadColor(colors.value(u"ripple"_q)),
	};
}

[[nodiscard]] std::optional<int> ReadButtonRadius(const QJsonValue &value) {
	if (value.isUndefined() || value.isNull()) return std::nullopt;
	const auto radius = value.toInt(-1);
	if (radius < 0 || radius > 64) {
		throw std::runtime_error("Button radius must be a whole number from 0 to 64.");
	}
	return radius;
}

[[nodiscard]] int ScaledRadius(int radius) {
	// ConvertScale rounds very small distances up to one. Zero means square.
	return radius ? style::ConvertScale(radius) : 0;
}

class ColorableButton {
public:
	virtual ~ColorableButton() = default;
	virtual void setColors(ButtonOverrides colors) = 0;
	virtual void setRadius(std::optional<int> radius) = 0;
};

// All native Telegram button roles are borderless by default and derive their
// surface tints directly from the active Telegram theme palette.
[[nodiscard]] ButtonOverrides RoundColors(const QString &variant) {
	if (variant == u"primary"_q) {
		return {};
	}
	if (variant == u"tonal"_q || variant == u"chip"_q) {
		const auto fg = st::windowFg->c;
		return {
			.text = fg,
			.background = WithAlpha(fg, 16),
			.hoverText = st::windowFgOver->c,
			.hoverBackground = WithAlpha(fg, 28),
			.ripple = WithAlpha(fg, 38),
		};
	}
	if (variant == u"tonal_accent"_q) {
		const auto accent = st::lightButtonFg->c;
		return {
			.text = accent,
			.background = WithAlpha(accent, 36),
			.hoverText = st::lightButtonFgOver->c,
			.hoverBackground = WithAlpha(accent, 56),
			.ripple = WithAlpha(accent, 64),
		};
	}
	if (variant == u"text"_q) {
		const auto accent = st::lightButtonFg->c;
		return {
			.text = accent,
			.background = WithAlpha(accent, 0),
			.hoverText = st::lightButtonFgOver->c,
			.hoverBackground = WithAlpha(accent, 31),
			.ripple = WithAlpha(accent, 51),
		};
	}
	if (variant == u"text_muted"_q) {
		const auto fg = st::windowFg->c;
		return {
			.text = st::windowSubTextFg->c,
			.background = WithAlpha(fg, 0),
			.hoverText = fg,
			.hoverBackground = WithAlpha(fg, 13),
			.ripple = WithAlpha(fg, 26),
		};
	}
	if (variant == u"text_danger"_q) {
		const auto red = st::attentionButtonFg->c;
		return {
			.text = red,
			.background = WithAlpha(red, 0),
			.hoverText = st::attentionButtonFgOver->c,
			.hoverBackground = WithAlpha(red, 31),
			.ripple = WithAlpha(red, 51),
		};
	}
	if (variant == u"danger"_q) {
		const auto red = st::attentionButtonFg->c;
		return {
			.text = red,
			.background = WithAlpha(red, st::settingsPluginSdkDangerAlpha),
			.hoverText = st::attentionButtonFgOver->c,
			.hoverBackground = WithAlpha(red, 56),
			.ripple = WithAlpha(red, 64),
		};
	}
	if (variant == u"code"_q) {
		const auto fg = st::windowFg->c;
		return {
			.text = st::lightButtonFg->c,
			.background = WithAlpha(fg, 16),
			.hoverText = st::lightButtonFgOver->c,
			.hoverBackground = WithAlpha(fg, 28),
			.ripple = WithAlpha(fg, 38),
		};
	}
	throw std::runtime_error("Unknown button variant.");
}

[[nodiscard]] QPainterPath ButtonShape(QRectF bounds, int radius) {
	auto path = QPainterPath();
	path.addRoundedRect(bounds, radius, radius);
	return path;
}

[[nodiscard]] QColor FilledButtonHoverColor(QColor fill, QColor text) {
	return anim::color(fill, text, st::settingsPluginSdkHoverBlend);
}

class PaletteRoundButton final : public Ui::RoundButton, public ColorableButton {
public:
	PaletteRoundButton(
		QWidget *parent,
		rpl::producer<QString> text,
		QString variant)
	: RoundButton(parent, std::move(text), ButtonStyle(variant))
	, _variant(std::move(variant)) {
		setTextTransform(Ui::RoundButtonTextTransform::NoTransform);
		if (_variant == u"chip"_q) {
			setFullRadius(true);
		}
		applyColors();
		style::PaletteChanged() | rpl::on_next([this] { applyColors(); }, lifetime());
	}

	void setColors(ButtonOverrides colors) override {
		_colors = std::move(colors);
		applyColors();
	}

	void setRadius(std::optional<int> radius) override {
		if (_radius == radius) return;
		_radius = radius;
		finishAnimating();
		applyColors();
	}

protected:
	void paintEvent(QPaintEvent *e) override {
		if (customShape()) {
			auto p = QPainter(this);
			const auto quality = PainterHighQualityEnabler(p);
			const auto bounds = rect().marginsRemoved(st().padding);
			const auto over = Highlighted(state());
			const auto fill = _fill.value_or(st().textBg->c);
			p.setBrush(_hoverFill
				? anim::color(fill, *_hoverFill, _hoverAnimation.value(over ? 1. : 0.))
				: over ? st().textBgOver->c : fill);
			p.setPen(_border ? QPen(*_border, _borderWidth) : QPen(Qt::NoPen));
			const auto inset = _border ? (_borderWidth / 2.) : 0.;
			const auto drawn = QRectF(myrtlrect(bounds)).adjusted(inset, inset, -inset, -inset);
			const auto corners = cornerRadius(bounds);
			p.drawRoundedRect(drawn, corners, corners);
		}
		RoundButton::paintEvent(e);
	}

	QImage prepareRippleMask() const override {
		if (!customShape()) return RoundButton::prepareRippleMask();
		const auto bounds = rect().marginsRemoved(st().padding);
		return Ui::RippleAnimation::RoundRectMask(bounds.size(), cornerRadius(bounds));
	}

	void onStateChanged(State was, StateChangeSource source) override {
		RoundButton::onStateChanged(was, source);
		const auto over = Highlighted(state());
		if (_hoverFill && over != Highlighted(was)) {
			_hoverAnimation.start([this] { update(); },
				_hoverAnimation.value(over ? 0. : 1.), over ? 1. : 0.,
				st::settingsPluginSdkHoverDuration);
		}
		if (_hoverText) applyText();
	}

private:
	[[nodiscard]] static bool Highlighted(State state) {
		return (state & (StateFlag::Over | StateFlag::Down))
			&& !(state & StateFlag::Disabled);
	}

	[[nodiscard]] bool customShape() const {
		return _radius.has_value()
			|| _fill.has_value()
			|| _hoverFill.has_value()
			|| _border.has_value();
	}

	[[nodiscard]] int cornerRadius(QRect bounds) const {
		return _radius ? ScaledRadius(*_radius) : (_variant == u"chip"_q)
			? bounds.height() / 2
			: st().radius;
	}

	void applyText() {
		setTextFgOverride(Highlighted(state()) && _hoverText ? _hoverText : _text);
	}

	void applyColors() {
		const auto role = RoundColors(_variant);
		_text = _colors.text ? _colors.text : role.text;
		_hoverText = _colors.hoverText ? _colors.hoverText : role.hoverText;
		_fill = _colors.background ? _colors.background : role.background;
		_border = _colors.border ? _colors.border : role.border;
		if (_border && !_fill) _fill = st().textBg->c;
		_hoverFill = _colors.hoverBackground ? _colors.hoverBackground : role.hoverBackground;
		if (!_hoverFill && _fill) {
			_hoverFill = FilledButtonHoverColor(*_fill, _text.value_or(st().textFg->c));
		}
		if (!_hoverFill) _hoverAnimation.stop();
		auto ripple = role.ripple;
		if (_colors.ripple || _colors.text || _colors.border) {
			ripple = _colors.ripple ? _colors.ripple : _colors.text ? _colors.text : _colors.border;
			ripple->setAlpha(st::settingsPluginSdkRippleAlpha);
		}
		_borderWidth = _colors.border ? style::ConvertScale(1) : 1.;
		applyText();
		setBrushOverride(customShape()
			? std::make_optional(QBrush(Qt::transparent))
			: std::nullopt);
		setPenOverride(std::nullopt);
		setRippleOverride(ripple);
		update();
	}

	const QString _variant;
	ButtonOverrides _colors;
	std::optional<QColor> _text;
	std::optional<QColor> _hoverText;
	std::optional<QColor> _fill;
	std::optional<QColor> _hoverFill;
	std::optional<QColor> _border;
	std::optional<int> _radius;
	Ui::Animations::Simple _hoverAnimation;
	qreal _borderWidth = 1.;
};

class PaletteSettingsButton : public Ui::SettingsButton, public ColorableButton {
public:
	PaletteSettingsButton(
		QWidget *parent,
		rpl::producer<QString> text,
		const style::SettingsButton &style,
		QString variant = {})
	: SettingsButton(parent, std::move(text), style)
	, _variant(std::move(variant)) {
		auto padding = st().padding;
		if (_variant == u"link"_q) {
			const auto arrowArea = st::settingsPluginSdkLinkArrowInset
				+ st::settingsPluginSdkLinkArrowSize;
			padding.setRight(std::max(padding.right(), arrowArea + st::settingsPluginSdkArrowGap));
		}
		if (padding != st().padding) setPaddingOverride(padding);
		_horizontalPadding = padding.left() + padding.right();
		refreshNaturalWidth();
		style::PaletteChanged() | rpl::on_next([this] {
			applyText();
			update();
		}, lifetime());
	}

	virtual void refreshNaturalWidth() {
		setNaturalWidth(fullTextWidth() + _horizontalPadding);
	}

	void setColors(ButtonOverrides colors) override {
		_colors = std::move(colors);
		applyText();
		update();
	}

	void setRadius(std::optional<int> radius) override {
		if (_radius == radius) return;
		_radius = radius;
		finishAnimating();
		update();
	}

protected:
	void paintEvent(QPaintEvent *e) override {
		const auto over = (isOver() || isDown()) && !isDisabled();
		const auto isLink = (_variant == u"link"_q);
		if (!_colors.background && !_colors.hoverBackground && !_colors.border
			&& !_colors.ripple && !_radius && !isLink) {
			SettingsButton::paintEvent(e);
			return;
		}
		auto p = QPainter(this);
		const auto defaultFill = isLink
			? (over ? WithAlpha(st::windowFg->c, 13) : QColor(0, 0, 0, 0))
			: (over ? st().textBgOver : st().textBg)->c;
		const auto fill = (over ? _colors.hoverBackground : std::nullopt)
			.value_or(_colors.background.value_or(defaultFill));
		const auto radius = _radius ? ScaledRadius(*_radius)
			: isLink ? st::settingsPluginRowRadius : 0;
		paintSurface(p, QRectF(rect()), radius, fill);
		paintText(p, over, width());
	}

	void paintSurface(QPainter &p, QRectF bounds, int radius, QColor fill) {
		const auto quality = PainterHighQualityEnabler(p);
		const auto path = ButtonShape(bounds, radius);
		if (fill.alpha() > 0) {
			p.fillPath(path, fill);
		}
		p.save();
		if (radius) p.setClipPath(path);
		auto ripple = _colors.ripple;
		if (ripple) ripple->setAlpha(st::settingsPluginSdkRippleAlpha);
		paintRipple(p, 0, 0, ripple ? &*ripple : nullptr);
		p.restore();
		if (_colors.border) {
			p.setPen(*_colors.border);
			p.setBrush(Qt::NoBrush);
			p.drawPath(ButtonShape(bounds.adjusted(.5, .5, -.5, -.5), radius));
		}
	}

	void onStateChanged(State was, StateChangeSource source) override {
		SettingsButton::onStateChanged(was, source);
		if (_colors.hoverText) applyText();
	}

	void applyText() {
		const auto over = (isOver() || isDown()) && !isDisabled();
		setColorOverride(over && _colors.hoverText ? _colors.hoverText : _colors.text);
	}

	void setHorizontalPadding(int padding) {
		_horizontalPadding = padding;
		refreshNaturalWidth();
	}

	ButtonOverrides _colors;
	std::optional<int> _radius;

private:
	const QString _variant;
	int _horizontalPadding = 0;
};

// Full-width clickable action row: left label (windowFg) + optional right
// accent action label (detail), transparent background with subtle 5% hover.
class ActionRowButton final : public PaletteSettingsButton {
public:
	ActionRowButton(QWidget *parent, rpl::producer<QString> text)
	: PaletteSettingsButton(parent, std::move(text), Style(), u"action_row"_q) {
	}

	void setDetail(QString detail) {
		_detail = std::move(detail);
		auto padding = st().padding;
		if (!_detail.isEmpty()) {
			padding.setRight(padding.right() + detailFont()->width(_detail) + style::ConvertScale(12));
		}
		setPaddingOverride(padding);
		setHorizontalPadding(padding.left() + padding.right());
		accessibilityNameChanged();
		update();
	}

	QString accessibilityName() override {
		return Ui::SettingsButton::accessibilityName()
			+ (_detail.isEmpty() ? QString() : u", "_q + _detail);
	}

protected:
	void paintEvent(QPaintEvent *) override {
		auto p = QPainter(this);
		const auto over = (isOver() || isDown()) && !isDisabled();
		const auto defaultFill = over
			? WithAlpha(st::windowFg->c, 13)
			: QColor(0, 0, 0, 0);
		const auto background = (over ? _colors.hoverBackground : std::nullopt)
			.value_or(_colors.background.value_or(defaultFill));
		const auto radius = _radius ? ScaledRadius(*_radius) : st::settingsPluginRowRadius;
		paintSurface(p, QRectF(rect()), radius, background);
		paintText(p, over, width());
		if (!_detail.isEmpty()) {
			const auto font = detailFont();
			p.setFont(font);
			p.setPen((over ? _colors.hoverText : std::nullopt).value_or(
				_colors.text.value_or(
					(over ? st::lightButtonFgOver : st::lightButtonFg)->c)));
			Ui::DrawTextRight(
				p,
				st().padding.right(),
				(height() - font->height) / 2,
				width(),
				_detail);
		}
	}

	QImage prepareRippleMask() const override {
		const auto radius = _radius ? ScaledRadius(*_radius) : st::settingsPluginRowRadius;
		return Ui::RippleAnimation::RoundRectMask(size(), radius);
	}

private:
	static const style::SettingsButton &Style() {
		static auto styles = std::map<int, style::SettingsButton>();
		const auto [entry, inserted] = styles.emplace(style::Scale(), st::settingsPluginPlainRow);
		if (inserted) {
			entry->second.padding = style::margins(
				style::ConvertScale(12),
				style::ConvertScale(10),
				style::ConvertScale(12),
				style::ConvertScale(10));
			entry->second.textBg = st::transparent;
			entry->second.textBgOver = st::transparent;
		}
		return entry->second;
	}

	static const style::font &detailFont() {
		return st::semiboldTextStyle.font;
	}

	QString _detail;
};

class ChoiceButton final : public PaletteSettingsButton {
public:
	ChoiceButton(QWidget *parent, rpl::producer<QString> text)
	: PaletteSettingsButton(parent, std::move(text), Style(), u"choice"_q) {
	}

	void setDetail(QString detail) {
		_detail = std::move(detail);
		auto padding = st().padding;
		padding.setRight(padding.right() + (_detail.isEmpty()
			? 0
			: st().style.font->width(_detail) + padding.left()));
		setPaddingOverride(padding);
		setHorizontalPadding(padding.left() + padding.right());
		accessibilityNameChanged();
		update();
	}

	void setSelected(bool selected) {
		_selected = selected;
		update();
	}

	QString accessibilityName() override {
		return Ui::SettingsButton::accessibilityName()
			+ (_detail.isEmpty() ? QString() : u", "_q + _detail);
	}

protected:
	void paintEvent(QPaintEvent *) override {
		auto p = QPainter(this);
		const auto over = (isOver() || isDown()) && !isDisabled();
		const auto fill = _selected
			? st::settingsPluginChoiceSelected->c
			: WithAlpha(st::windowFg->c, over ? 24 : 14);
		const auto background = (over ? _colors.hoverBackground : std::nullopt)
			.value_or(_colors.background.value_or(fill));
		const auto radius = _radius ? ScaledRadius(*_radius) : st::settingsPluginRowRadius;
		paintSurface(p, QRectF(rect()), radius, background);
		paintText(p, _selected, width());
		if (!_detail.isEmpty()) {
			const auto font = st().style.font;
			p.setFont(font);
			p.setPen((over ? _colors.hoverText : std::nullopt).value_or(
				_colors.text.value_or((_selected ? st::windowFgActive : st::windowSubTextFg)->c)));
			Ui::DrawTextRight(p, st().padding.right(), (height() - font->height) / 2,
				width(), _detail);
		}
	}

	QImage prepareRippleMask() const override {
		const auto radius = _radius ? ScaledRadius(*_radius) : st::settingsPluginRowRadius;
		return Ui::RippleAnimation::RoundRectMask(size(), radius);
	}

private:
	static const style::SettingsButton &Style() {
		static auto styles = std::map<int, style::SettingsButton>();
		const auto [entry, inserted] = styles.emplace(style::Scale(), st::settingsPluginChoice);
		if (inserted) {
			entry->second.height = std::max(
				entry->second.style.font->height,
				st::settingsPluginChoiceHeight);
		}
		return entry->second;
	}

	QString _detail;
	bool _selected = false;
};

// Native Telegram Settings row with a round toggle on the trailing edge.
class PluginToggleRow final : public Ui::SettingsButton {
public:
	PluginToggleRow(
		QWidget *parent,
		rpl::producer<QString> text,
		bool initial,
		Fn<void(bool)> onToggle)
	: SettingsButton(parent, std::move(text), Style())
	, _onToggle(std::move(onToggle)) {
		setAllowTextLines();
		toggleOn(_toggles.events_starting_with_copy(initial));
		toggledChanges() | rpl::on_next([this](bool checked) {
			if (!_settingProgrammatically && _onToggle) {
				_onToggle(checked);
			}
		}, lifetime());
		refreshNaturalWidth();
	}

	void setPluginValue(bool checked) {
		if (toggled() == checked) return;
		_settingProgrammatically = true;
		const auto guard = gsl::finally([this] { _settingProgrammatically = false; });
		_toggles.fire_copy(checked);
	}

	void refreshNaturalWidth() {
		const auto &s = st();
		const auto toggleWidth = s.toggleSkip + s.toggle.width + s.toggle.diameter + 2 * s.toggle.border;
		setNaturalWidth(fullTextWidth() + s.padding.left() + s.padding.right() + toggleWidth);
	}

protected:
	void paintEvent(QPaintEvent *e) override {
		const auto over = (isOver() || isDown()) && !isDisabled();
		if (over) {
			auto p = QPainter(this);
			const auto quality = PainterHighQualityEnabler(p);
			p.setPen(Qt::NoPen);
			p.setBrush(WithAlpha(st::windowFg->c, 13));
			p.drawRoundedRect(rect(), st::settingsPluginRowRadius, st::settingsPluginRowRadius);
		}
		SettingsButton::paintEvent(e);
	}

	QImage prepareRippleMask() const override {
		return Ui::RippleAnimation::RoundRectMask(size(), st::settingsPluginRowRadius);
	}

private:
	static const style::SettingsButton &Style() {
		static auto styles = std::map<int, style::SettingsButton>();
		const auto [entry, inserted] = styles.emplace(style::Scale(), st::settingsPluginSettingRow);
		if (inserted) {
			entry->second.padding = style::margins(
				style::ConvertScale(12),
				style::ConvertScale(10),
				style::ConvertScale(12),
				style::ConvertScale(10));
			entry->second.textBg = st::transparent;
			entry->second.textBgOver = st::transparent;
		}
		return entry->second;
	}

	rpl::event_stream<bool> _toggles;
	Fn<void(bool)> _onToggle;
	bool _settingProgrammatically = false;
};

class SearchField final : public Ui::InputField {
public:
	SearchField(QWidget *parent, QString placeholder, QString text)
	: InputField(parent, Style(), Mode::SingleLine, rpl::single(std::move(placeholder)),
		TextWithTags{ std::move(text) }) {
	}

protected:
	void paintEvent(QPaintEvent *e) override {
		InputField::paintEvent(e);
		auto p = QPainter(this);
		const auto &icon = st::menuIconSearch;
		icon.paint(p, style::ConvertScale(9), (height() - icon.height()) / 2, width());
	}

private:
	static const style::InputField &Style() {
		static auto styles = std::map<int, style::InputField>();
		const auto [entry, inserted] = styles.emplace(
			style::Scale(),
			st::defaultMultiSelectSearchField);
		if (inserted) {
			auto &style = entry->second;
			const auto left = st::menuIconSearch.width() + style::ConvertScale(16);
			const auto top = style::ConvertScale(9);
			style.heightMin = style::ConvertScale(34);
			style.textMargins = QMargins(left, top, style::ConvertScale(9), 0);
			style.placeholderMargins = QMargins();
			style.textBg = style.textBgActive = st::windowBg;
			style.border = style::ConvertScale(1);
			style.borderRadius = style::ConvertScale(6);
		}
		return entry->second;
	}
};

class ContentFrame final : public Ui::RpWidget {
public:
	ContentFrame(
		QWidget *parent,
		object_ptr<Ui::RpWidget> child,
		int padding,
		int cap,
		bool card,
		int radius = -1,
		bool bordered = false)
	: RpWidget(parent)
	, _child(child.release())
	, _padding(padding)
	, _cap(cap)
	, _card(card)
	, _radius(radius >= 0 ? radius : style::ConvertScale(12))
	, _bordered(bordered) {
		_child->setParent(this);
		_child->show();
		_child->heightValue() | rpl::skip(1) | rpl::on_next([=, this] {
			if (!_resizing) resizeToWidth(width());
		}, lifetime());
		style::PaletteChanged() | rpl::on_next([this] { update(); }, lifetime());
	}

	void setBackground(std::optional<QColor> background) {
		_background = std::move(background);
		update();
	}

	void setBordered(bool bordered) {
		if (_bordered != bordered) {
			_bordered = bordered;
			update();
		}
	}

	[[nodiscard]] int computeNaturalWidth() const {
		const auto content = NaturalWidth(_child) + _padding * 2;
		return _cap ? std::min(content, _cap) : content;
	}

protected:
	int resizeGetHeight(int width) override {
		_resizing = true;
		const auto guard = gsl::finally([&] { _resizing = false; });
		const auto outer = _cap ? std::min(width, _cap) : width;
		const auto margins = _child->getMargins();
		_child->resizeToWidth(std::max(outer - _padding * 2 - margins.left() - margins.right(), 0));
		_child->move((width - _child->width()) / 2, _padding);
		return _child->height() + _padding * 2;
	}

	void paintEvent(QPaintEvent *) override {
		if (!_card) return;
		auto p = QPainter(this);
		p.setRenderHint(QPainter::Antialiasing);
		auto background = st::windowBgOver->c;
		background.setAlpha(125);
		p.setBrush(_background.value_or(background));
		if (_bordered) {
			p.setPen(QPen(WithAlpha(st::windowFg->c, 20), style::ConvertScale(1)));
			const auto inset = style::ConvertScale(1) / 2.;
			p.drawRoundedRect(QRectF(rect()).adjusted(inset, inset, -inset, -inset), _radius, _radius);
		} else {
			p.setPen(Qt::NoPen);
			p.drawRoundedRect(rect(), _radius, _radius);
		}
	}

private:
	const not_null<Ui::RpWidget*> _child;
	const int _padding;
	const int _cap;
	const bool _card;
	const int _radius;
	bool _bordered = false;
	std::optional<QColor> _background;
	bool _resizing = false;
};

class Meter final : public Ui::RpWidget {
public:
	explicit Meter(QWidget *parent) : RpWidget(parent) { resize(1, style::ConvertScale(5)); }
	void setValue(double value) {
		_value = std::clamp(value, 0., 1.);
		update();
	}
protected:
	void paintEvent(QPaintEvent *) override {
		auto p = QPainter(this);
		p.setRenderHint(QPainter::Antialiasing);
		p.setPen(Qt::NoPen);
		p.setBrush(st::shadowFg);
		p.drawRoundedRect(rect(), height() / 2., height() / 2.);
		if (_value > 0.) {
			p.setBrush(st::windowBgActive);
			p.drawRoundedRect(QRectF(0, 0, width() * _value, height()), height() / 2., height() / 2.);
		}
	}
private:
	double _value = 0.;
};

class PluginSlider final : public Ui::MediaSlider {
public:
	PluginSlider(QWidget *parent, int minimum, int maximum, Fn<void(int)> changed)
	: MediaSlider(parent, st::defaultContinuousSlider)
	, _minimum(minimum)
	, _span(maximum - minimum)
	, _changed(std::move(changed)) {
		setAlwaysDisplayMarker(true);
		setFocusPolicy(Qt::StrongFocus);
		resize(1, std::max(st::defaultContinuousSlider.seekSize.height(), style::ConvertScale(24)));
		setChangeProgressCallback([this](double value) { report(value); });
		setChangeFinishedCallback([this](double value) { report(value); });
	}

	void setPluginValue(int value) {
		_lastReported = std::clamp(value, _minimum, _minimum + _span);
		setValue(double(_lastReported - _minimum) / _span);
	}

	QString accessibilityValue() const override {
		return QString::number(toInteger(value()));
	}

protected:
	void mouseMoveEvent(QMouseEvent *e) override {
		MediaSlider::mouseMoveEvent(e);
		if (isChanging()) report(value());
	}

private:
	[[nodiscard]] int toInteger(double value) const {
		return _minimum + int(std::round(value * _span));
	}

	void report(double value) {
		const auto current = toInteger(value);
		if (current != _lastReported) {
			_lastReported = current;
			_changed(current);
		}
	}

	const int _minimum;
	const int _span;
	const Fn<void(int)> _changed;
	int _lastReported = 0;
};

class Canvas final : public Ui::RpWidget {
public:
	void setHeight(int height) {
		_height = std::clamp(height, 1, kMaximumCanvasHeight);
	}

	Canvas(QWidget *parent, int height, Fn<void(int, int)> clicked)
	: RpWidget(parent)
	, _height(std::clamp(height, 1, kMaximumCanvasHeight))
	, _clicked(std::move(clicked)) {
		resize(width(), _height);
	}

	void setCommands(const QJsonArray &commands) {
		_ops = ParsePaintOps(commands, kMaximumCanvasOps);
		update();
	}

protected:
	int resizeGetHeight(int) override {
		return _height;
	}

	void paintEvent(QPaintEvent *) override {
		auto p = QPainter(this);
		p.setRenderHint(QPainter::Antialiasing);
		PaintOps(p, _ops, rect());
	}

	void mousePressEvent(QMouseEvent *e) override {
		if (_clicked && e->button() == Qt::LeftButton) {
			_clicked(e->pos().x(), e->pos().y());
		}
	}

private:
	int _height = 0;
	const Fn<void(int, int)> _clicked;
	std::vector<PaintOp> _ops;
};

class Picture final : public Ui::RpWidget {
public:
	Picture(QWidget *parent, QImage image, int height)
	: RpWidget(parent)
	, _image(std::move(image))
	, _height(std::clamp(
		height > 0 ? style::ConvertScale(height) : _image.height(),
		1,
		kMaximumCanvasHeight)) {
		resize(width(), _height);
	}

protected:
	int resizeGetHeight(int) override {
		return _height;
	}

	void paintEvent(QPaintEvent *) override {
		auto p = QPainter(this);
		p.setRenderHint(QPainter::SmoothPixmapTransform);
		const auto scaled = _image.size().scaled(
			size(),
			Qt::KeepAspectRatio);
		p.drawImage(QRect(QPoint(), scaled), _image);
	}

private:
	const QImage _image;
	const int _height = 0;
};

class PluginWebView final : public Ui::RpWidget {
public:
	PluginWebView(QWidget *parent, QString html, int height, Fn<void(QJsonValue)> onMessage)
	: RpWidget(parent)
	, _height(std::clamp(height, style::ConvertScale(60), kMaximumCanvasHeight))
	, _onMessage(std::move(onMessage)) {
		resize(width(), _height);
#if !defined(OVYGRAM_UI_PREVIEW)
		_webview = std::make_unique<Webview::Window>(
			this,
			Webview::WindowConfig{
				.opaqueBg = st::windowBg->c,
				.safe = true,
			});
		const auto raw = _webview.get();
		if (!raw->widget()) {
			_webview = nullptr;
			showFallback(Tr(
				u"WebView is unavailable on this system."_q,
				u"WebView недоступен в этой системе."_q));
			return;
		}
		raw->widget()->show();
		sizeValue() | rpl::on_next([raw](QSize size) {
			if (const auto w = raw->widget()) {
				w->setGeometry(QRect(QPoint(), size));
			}
		}, lifetime());
		raw->setNavigationPolicyHandler([](const QString &uri, bool newWindow) {
			if (newWindow) return false;
			return uri == u"about:blank"_q || uri.contains(u"ovygram-plugin/"_q);
		});
		raw->setMessageHandler([this](const QJsonDocument &message) {
			crl::on_main(this, [this, message] {
				if (!_onMessage || !message.isObject()) return;
				const auto obj = message.object();
				if (obj.contains(u"payload"_q)) {
					_onMessage(obj.value(u"payload"_q));
				}
			});
		});
		raw->setDataRequestHandler([this](Webview::DataRequest request) {
			const auto pos = request.id.find('#');
			if (pos != request.id.npos) {
				request.id = request.id.substr(0, pos);
			}
			if (request.id != _currentRequestId || _documentBytes.isEmpty()) {
				return Webview::DataResult::Failed;
			}
			request.done({
				.stream = std::make_unique<Webview::DataStreamFromMemory>(
					QByteArray(_documentBytes),
					std::string("text/html; charset=utf-8")),
			});
			return Webview::DataResult::Done;
		});
		raw->init(BridgeScript());
		style::PaletteChanged() | rpl::on_next([this] {
			applyThemeVariables();
		}, lifetime());
		setHtml(std::move(html));
#else
		Q_UNUSED(html);
		showFallback(Tr(
			u"Offline WebView (preview placeholder)"_q,
			u"Офлайн WebView (заглушка превью)"_q));
#endif
	}

	void setHtml(QString html) {
		const auto bytes = html.toUtf8();
		if (bytes.size() > kMaximumWebViewBytes) {
			throw std::runtime_error("WebView HTML exceeds the 2 MB limit.");
		}
#if !defined(OVYGRAM_UI_PREVIEW)
		if (!_webview) return;
		++_version;
		_currentRequestId = "ovygram-plugin/" + std::to_string(_version) + "/index.html";
		_documentBytes = BuildDocument(html);
		_webview->navigateToData(QString::fromUtf8(
			_currentRequestId.data(),
			int(_currentRequestId.size())));
#endif
	}

	void postMessage(const QJsonValue &payload) {
#if !defined(OVYGRAM_UI_PREVIEW)
		if (!_webview) return;
		const auto envelope = QJsonObject{ { u"payload"_q, payload } };
		const auto json = QJsonDocument(envelope).toJson(QJsonDocument::Compact);
		if (json.size() > kMaximumWebViewBytes) {
			throw std::runtime_error("WebView message exceeds the 2 MB limit.");
		}
		_webview->eval(
			QByteArrayLiteral("if(window.ovygram&&window.ovygram._dispatch){window.ovygram._dispatch((")
			+ json
			+ QByteArrayLiteral(").payload);}"));
#else
		Q_UNUSED(payload);
#endif
	}

protected:
	int resizeGetHeight(int) override {
		return _height;
	}

	void paintEvent(QPaintEvent *) override {
		if (!_fallback) return;
		auto p = QPainter(this);
		p.setRenderHint(QPainter::Antialiasing);
		p.setPen(Qt::NoPen);
		p.setBrush(WithAlpha(st::windowFg->c, 12));
		p.drawRoundedRect(rect(), style::ConvertScale(10), style::ConvertScale(10));
	}

private:
	void showFallback(const QString &text) {
		_fallback = Ui::CreateChild<Ui::FlatLabel>(this, text, st::settingsPluginCardMeta);
		_fallback->show();
		sizeValue() | rpl::on_next([this](QSize size) {
			const auto pad = style::ConvertScale(16);
			_fallback->resizeToWidth(std::max(size.width() - pad * 2, 1));
			_fallback->move(
				(size.width() - _fallback->width()) / 2,
				(size.height() - _fallback->height()) / 2);
		}, lifetime());
	}

#if !defined(OVYGRAM_UI_PREVIEW)
	[[nodiscard]] static QByteArray BridgeScript() {
		return QByteArrayLiteral(
			"(function(){"
			"if(window.ovygram)return;"
			"window.ovygram={"
			"_listeners:[],"
			"postMessage:function(payload){"
			"if(window.external&&typeof window.external.invoke==='function'){"
			"window.external.invoke(JSON.stringify({payload:payload===undefined?null:payload}));"
			"}"
			"},"
			"onMessage:function(fn){"
			"if(typeof fn==='function'){this._listeners.push(fn);}"
			"},"
			"_dispatch:function(payload){"
			"for(var i=0;i<this._listeners.length;i++){"
			"try{this._listeners[i](payload);}catch(e){}"
			"}"
			"}"
			"};"
			"})();");
	}

	[[nodiscard]] static QString ThemeCssDeclarations() {
		const auto hex = [](const QColor &c) {
			return c.name(QColor::HexRgb);
		};
		const auto rgba = [](const QColor &c, double alpha) {
			return u"rgba(%1,%2,%3,%4)"_q
				.arg(c.red()).arg(c.green()).arg(c.blue())
				.arg(QString::number(alpha, 'f', 2));
		};
		return u"--tg-bg:%1;"
			"--tg-surface:%2;"
			"--tg-elevated:%3;"
			"--tg-text:%4;"
			"--tg-muted:%5;"
			"--tg-accent:%6;"
			"--tg-green:%7;"
			"--tg-red:%8;"
			"--tg-divider:%9;"_q
			.arg(hex(st::windowBg->c))
			.arg(hex(st::windowBgOver->c))
			.arg(hex(st::windowBgRipple->c))
			.arg(hex(st::windowFg->c))
			.arg(hex(st::windowSubTextFg->c))
			.arg(hex(st::lightButtonFg->c))
			.arg(hex(PluginTrustColor(u"verified"_q)))
			.arg(hex(st::attentionButtonFg->c))
			.arg(rgba(st::windowFg->c, 0.08));
	}

	[[nodiscard]] static QByteArray BuildDocument(const QString &html) {
		const auto headInject = u"<meta charset=\"utf-8\">"
			"<meta http-equiv=\"Content-Security-Policy\" "
			"content=\"default-src 'none'; style-src 'unsafe-inline'; script-src 'unsafe-inline'; img-src data:;\">"
			"<style id=\"ovygram-theme\">"
			":root{"_q + ThemeCssDeclarations() + u"}"
			"html,body{margin:0;padding:0;background:var(--tg-bg);color:var(--tg-text);"
			"font-family:-apple-system,BlinkMacSystemFont,'Segoe UI',Roboto,sans-serif;font-size:14px;}"
			"</style>"_q;
		const auto trimmed = html.trimmed();
		static const auto headPattern = QRegularExpression(
			u"<head[^>]*>"_q,
			QRegularExpression::CaseInsensitiveOption);
		const auto match = headPattern.match(trimmed);
		if (match.hasMatch()) {
			auto doc = trimmed;
			doc.insert(match.capturedEnd(), headInject);
			return doc.toUtf8();
		}
		if (trimmed.startsWith(u"<!doctype"_q, Qt::CaseInsensitive)
			|| trimmed.startsWith(u"<html"_q, Qt::CaseInsensitive)) {
			return (headInject + trimmed).toUtf8();
		}
		return (u"<!doctype html><html><head>"_q
			+ headInject
			+ u"</head><body>"_q
			+ html
			+ u"</body></html>"_q).toUtf8();
	}

	void applyThemeVariables() {
		if (!_webview) return;
		const auto css = ThemeCssDeclarations();
		const auto js = u"(function(){"
			"var r=document.documentElement;if(!r)return;"
			"var pairs=%1.split(';');"
			"for(var i=0;i<pairs.length;i++){"
			"var kv=pairs[i].split(':');"
			"if(kv.length===2)r.style.setProperty(kv[0],kv[1]);"
			"}"
			"})();"_q.arg(QString::fromUtf8(
				QJsonDocument(QJsonArray{ css }).toJson(QJsonDocument::Compact)).mid(1).chopped(1));
		_webview->eval(js.toUtf8());
	}

	std::unique_ptr<Webview::Window> _webview;
	std::string _currentRequestId;
	QByteArray _documentBytes;
	int _version = 0;
#endif
	const int _height;
	Fn<void(QJsonValue)> _onMessage;
	Ui::FlatLabel *_fallback = nullptr;
};

// Lays children out horizontally. Each child has a fixed width, its natural
// width ("fit") or a share of the remaining width ("stretch"), and the
// children are aligned vertically inside the row.
class Row final : public Ui::RpWidget {
public:
	struct Size {
		int fixed = -1;
		bool fit = false;
		int stretch = 1;
	};

	Row(QWidget *parent, Qt::Alignment align, int spacing, bool wrap = false)
	: RpWidget(parent)
	, _align(align)
	, _spacing(spacing)
	, _wrap(wrap) {
	}

	void add(object_ptr<Ui::RpWidget> child, Size size, bool visible) {
		const auto raw = child.release();
		raw->setParent(this);
		raw->setVisible(visible);
		_children.push_back({ raw, size });
		raw->heightValue(
		) | rpl::skip(1) | rpl::on_next([=, this] {
			if (!_resizing) {
				resizeToWidth(width());
			}
		}, lifetime());
	}

	[[nodiscard]] int computeNaturalWidth() const {
		auto total = 0;
		auto visibleCount = 0;
		for (const auto &child : _children) {
			if (!child.widget || child.widget->isHidden()) {
				continue;
			}
			const auto w = (child.size.fixed >= 0)
				? child.size.fixed
				: NaturalWidth(child.widget.data());
			total += w;
			++visibleCount;
		}
		if (visibleCount > 1) {
			total += _spacing * (visibleCount - 1);
		}
		return total;
	}

protected:
	int resizeGetHeight(int newWidth) override {
		std::erase_if(_children, [](const Child &child) {
			return !child.widget;
		});
		auto children = std::vector<Child>();
		for (const auto &child : _children) {
			if (!child.widget->isHidden()) {
				children.push_back(child);
			}
		}
		const auto count = int(children.size());
		if (!count) {
			return 0;
		}
		_resizing = true;
		const auto guard = gsl::finally([&] { _resizing = false; });
		if (_wrap) {
			auto desired = std::vector<int>();
			desired.reserve(count);
			auto total = _spacing * (count - 1);
			for (const auto &child : children) {
				const auto width = child.size.fixed >= 0
					? child.size.fixed
					: NaturalWidth(child.widget.data());
				desired.push_back(width);
				total += width;
			}
			if (total > newWidth) {
				return layoutWrapped(children, desired, std::max(newWidth, 1));
			}
		}
		const auto spacing = (count > 1)
			? std::min(_spacing, std::max(newWidth - count, 0) / (count - 1))
			: 0;
		const auto available = std::max(newWidth - spacing * (count - 1), 0);
		auto widths = std::vector<int>(count, -1);
		auto used = 0;
		auto weights = 0;
		for (auto i = 0; i != count; ++i) {
			const auto &[widget, size] = children[i];
			if (size.fixed >= 0) {
				widths[i] = size.fixed;
			} else if (size.fit || size.stretch <= 0) {
				widths[i] = NaturalWidth(widget.data());
			} else {
				weights += size.stretch;
				continue;
			}
			used += widths[i];
		}
		auto remaining = std::max(available - used, 0);
		auto reserved = std::min(available, used);
		for (auto i = 0; i != count; ++i) {
			if (widths[i] < 0) {
				const auto stretch = children[i].size.stretch;
				widths[i] = weights ? (remaining * stretch / weights) : 0;
				remaining -= widths[i];
				weights -= stretch;
			} else if (used) {
				const auto requested = widths[i];
				widths[i] = int(qint64(reserved) * requested / used);
				reserved -= widths[i];
				used -= requested;
			}
		}
		for (auto i = 0; i != count; ++i) {
			resizeChild(children[i].widget.data(), widths[i]);
		}
		return placeLine(children, 0, count, newWidth, 0, spacing);
	}

private:
	struct Child {
		QPointer<Ui::RpWidget> widget;
		Size size;
	};

	void resizeChild(not_null<Ui::RpWidget*> widget, int width) {
		if (const auto button = dynamic_cast<Ui::RoundButton*>(widget.get())) {
			button->setFullWidth(std::max(width, 1));
		} else {
			const auto margins = widget->getMargins();
			widget->resizeToWidth(std::max(width - margins.left() - margins.right(), 1));
		}
	}

	int placeLine(const std::vector<Child> &children, int first, int last, int width, int top, int spacing) {
		auto height = 0;
		for (auto i = first; i != last; ++i) {
			height = std::max(height, children[i].widget->height());
		}
		auto left = 0;
		for (auto i = first; i != last; ++i) {
			const auto widget = children[i].widget.data();
			const auto shift = (_align & Qt::AlignBottom)
				? (height - widget->height())
				: (_align & Qt::AlignVCenter)
				? (height - widget->height()) / 2
				: 0;
			const auto margins = widget->getMargins();
			widget->moveToLeft(left + margins.left(), top + shift + margins.top(), width);
			left += widget->width() + spacing;
		}
		return height;
	}

	int layoutWrapped(const std::vector<Child> &children, const std::vector<int> &desired, int width) {
		auto top = 0;
		auto lineStart = 0;
		auto used = 0;
		const auto count = int(desired.size());
		for (auto i = 0; i != count; ++i) {
			const auto childWidth = std::clamp(desired[i], 1, width);
			if (i != lineStart && used + _spacing + childWidth > width) {
				top += placeLine(children, lineStart, i, width, top, _spacing) + _spacing;
				lineStart = i;
				used = 0;
			}
			resizeChild(children[i].widget.data(), childWidth);
			used += (i == lineStart ? 0 : _spacing) + children[i].widget->width();
		}
		return top + placeLine(children, lineStart, count, width, top, _spacing);
	}

	const Qt::Alignment _align;
	const int _spacing = 0;
	const bool _wrap = false;
	std::vector<Child> _children;
	bool _resizing = false;
};

[[nodiscard]] int NaturalWidth(not_null<Ui::RpWidget*> widget) {
	const auto margins = widget->getMargins();
	if (const auto label = dynamic_cast<Ui::FlatLabel*>(widget.get())) {
		return label->textMaxWidth() + margins.left() + margins.right();
	} else if (const auto button = dynamic_cast<Ui::RoundButton*>(widget.get())) {
		button->setFullWidth(0);
		return button->width();
	} else if (const auto row = dynamic_cast<Row*>(widget.get())) {
		return row->computeNaturalWidth() + margins.left() + margins.right();
	} else if (const auto frame = dynamic_cast<ContentFrame*>(widget.get())) {
		return frame->computeNaturalWidth() + margins.left() + margins.right();
	} else if (const auto wrap = dynamic_cast<Ui::SlideWrap<>*>(widget.get())) {
		if (!wrap->toggled()) {
			return 0;
		}
		if (const auto inner = wrap->entity()) {
			return NaturalWidth(inner) + margins.left() + margins.right();
		}
		return 0;
	} else if (const auto layout = dynamic_cast<Ui::VerticalLayout*>(widget.get())) {
		auto widest = 0;
		for (auto i = 0, count = layout->count(); i != count; ++i) {
			const auto child = layout->widgetAt(i);
			if (!child->isHidden()) {
				widest = std::max(widest, NaturalWidth(child));
			}
		}
		return widest + margins.left() + margins.right();
	}
	const auto result = widget->naturalWidth();
	return (result > 0)
		? result + margins.left() + margins.right()
		: std::max(widget->sizeHint().width(), 0);
}

} // namespace

object_ptr<Ui::RpWidget> PluginUiTree::build(
		QWidget *parent,
		const QJsonObject &node,
		const Event &event,
		int depth,
		bool allowWebView) {
	if (depth > kMaximumDepth || ++_count > kMaximumNodes) {
		throw std::runtime_error("UI tree is too deep or too large.");
	}
	const auto type = node.value(u"type"_q).toString();
	const auto id = node.value(u"id"_q).toString();
	const auto text = node.value(u"text"_q).toString();
	const auto sender = [=](const QString &kind, QJsonValue value) {
		event(id, kind, std::move(value));
	};
	auto result = object_ptr<Ui::RpWidget>(nullptr);
	if (type == u"column"_q || type == u"card"_q) {
		auto column = object_ptr<Ui::VerticalLayout>(parent);
		const auto gap = node.contains(u"gap"_q)
			? style::ConvertScale(std::clamp(node.value(u"gap"_q).toInt(), 0, 48))
			: 2 * style::ConvertScale(kColumnSkip);
		const auto margins = QMargins(0, gap / 2, 0, (gap + 1) / 2);
		for (const auto &value : node.value(u"children"_q).toArray()) {
			const auto child = value.toObject();
			auto widget = build(column.data(), child, event, depth + 1, allowWebView);
			const auto wrap = column->add(
				object_ptr<Ui::SlideWrap<>>(column.data(), std::move(widget), margins));
			wrap->toggle(child.value(u"visible"_q).toBool(true), anim::type::instant);
		}
		if (type == u"card"_q) {
			const auto padding = node.contains(u"padding"_q)
				? style::ConvertScale(std::clamp(node.value(u"padding"_q).toInt(), 0, 32))
				: style::ConvertScale(16);
			const auto radius = node.contains(u"radius"_q)
				? ScaledRadius(std::clamp(node.value(u"radius"_q).toInt(), 0, 24))
				: -1;
			const auto bordered = node.value(u"bordered"_q).toBool(false);
			auto card = object_ptr<ContentFrame>(
				parent,
				std::move(column),
				padding,
				0,
				true,
				radius,
				bordered);
			card->setBackground(ReadColor(node.value(u"background"_q)));
			result = std::move(card);
		} else {
			result = std::move(column);
		}
	} else if (type == u"progress"_q) {
		auto meter = object_ptr<Meter>(parent);
		meter->setValue(node.value(u"value"_q).toDouble());
		result = std::move(meter);
	} else if (type == u"divider"_q) {
		auto line = object_ptr<Ui::RpWidget>(parent);
		const auto raw = line.data();
		raw->resize(1, st::lineWidth);
		raw->paintRequest() | rpl::on_next([=](QRect rect) {
			QPainter(raw).fillRect(rect, st::shadowFg);
		}, raw->lifetime());
		result = std::move(line);
	} else if (type == u"dot"_q) {
		auto dot = object_ptr<StatusDot>(parent, node.value(u"size"_q).toInt(7));
		dot->setTone(node.value(u"tone"_q).toString(u"positive"_q));
		dot->setColor(ReadColor(node.value(u"color"_q)));
		result = std::move(dot);
	} else if (type == u"row"_q) {
		const auto align = node.value(u"align"_q).toString(u"center"_q);
		auto row = object_ptr<Row>(
			parent,
			(align == u"top"_q) ? Qt::AlignTop
				: (align == u"bottom"_q) ? Qt::AlignBottom
				: (align == u"center"_q) ? Qt::AlignVCenter
				: throw std::runtime_error("Row align must be top, center or bottom."),
			style::ConvertScale(std::clamp(node.value(u"spacing"_q).toInt(kRowSkip), 0, 200)),
			node.value(u"wrap"_q).toBool());
		for (const auto &value : node.value(u"children"_q).toArray()) {
			const auto child = value.toObject();
			auto size = Row::Size();
			const auto width = child.value(u"width"_q);
			if (width.isString()) {
				if (width.toString() != u"fit"_q) {
					throw std::runtime_error("Width must be a number or \"fit\".");
				}
				size.fit = true;
			} else if (width.isDouble()) {
				size.fixed = style::ConvertScale(std::clamp(width.toInt(), 0, 4000));
			}
			if (child.contains(u"stretch"_q)) {
				size.stretch = std::clamp(child.value(u"stretch"_q).toInt(), 0, 100);
			}
			row->add(build(row.data(), child, event, depth + 1, allowWebView), size,
				child.value(u"visible"_q).toBool(true));
		}
		result = std::move(row);
	} else if (type == u"text"_q) {
		const auto align = node.value(u"align"_q).toString(u"left"_q);
		const auto bold = node.value(u"bold"_q).toBool();
		const auto mono = node.value(u"mono"_q).toBool();
		const auto size = node.value(u"size"_q).toString(u"body"_q);
		auto label = object_ptr<PaletteLabel>(parent, text, LabelStyle(
			(align == u"center"_q) ? style::al_top
				: (align == u"right"_q) ? style::al_topright
				: (align == u"left"_q) ? style::al_topleft
				: throw std::runtime_error("Text align must be left, center or right."),
			size, bold, mono));
		label->setTone(node.value(u"tone"_q).toString());
		label->setColor(ReadColor(node.value(u"color"_q)));
		if (node.value(u"selectable"_q).toBool()) {
			label->setSelectable(true);
		}
		result = std::move(label);
	} else if (type == u"button"_q) {
		const auto variant = node.value(u"variant"_q).toString(u"primary"_q);
		const auto value = std::make_shared<rpl::variable<QString>>(text);
		_texts[id] = value;
		if (variant == u"choice"_q) {
			auto button = object_ptr<ChoiceButton>(parent, value->value());
			button->setDetail(node.value(u"detail"_q).toString());
			button->setSelected(node.value(u"selected"_q).toBool());
			button->setClickedCallback([=] { sender(u"click"_q, QJsonValue()); });
			result = std::move(button);
		} else if (variant == u"action_row"_q) {
			auto button = object_ptr<ActionRowButton>(parent, value->value());
			button->setDetail(node.value(u"detail"_q).toString());
			button->setClickedCallback([=] { sender(u"click"_q, QJsonValue()); });
			result = std::move(button);
		} else if (variant == u"link"_q) {
			auto button = object_ptr<PaletteSettingsButton>(
				parent, value->value(), st::settingsPluginPlainRow, variant);
			const auto raw = button.data();
			const auto icon = Ui::CreateChild<Ui::RpWidget>(raw);
			const auto size = st::settingsPluginSdkLinkArrowSize;
			icon->resize(size, size);
			icon->setAttribute(Qt::WA_TransparentForMouseEvents);
			icon->paintRequest() | rpl::on_next([=](QRect) {
				auto p = QPainter(icon);
				p.setRenderHint(QPainter::Antialiasing);
				auto pen = QPen(st::settingsPluginLabelAccent->c, style::ConvertScale(2));
				pen.setCapStyle(Qt::RoundCap);
				p.setPen(pen);
				const auto from = style::RightToLeft() ? .65 : .35;
				const auto to = 1. - from;
				p.drawLine(QPointF(size * from, size * .22), QPointF(size * to, size * .50));
				p.drawLine(QPointF(size * to, size * .50), QPointF(size * from, size * .78));
			}, icon->lifetime());
			raw->sizeValue() | rpl::on_next([=](QSize outer) {
				const auto inset = st::settingsPluginSdkLinkArrowInset;
				icon->moveToRight(inset, (outer.height() - size) / 2);
				icon->setVisible(outer.width() >= inset + size);
			}, icon->lifetime());
			button->setClickedCallback([=] { sender(u"click"_q, QJsonValue()); });
			result = std::move(button);
		} else if (variant == u"settings_row"_q) {
			auto button = object_ptr<PaletteSettingsButton>(
				parent, value->value(), st::settingsPluginPlainRow, variant);
			button->setClickedCallback([=] { sender(u"click"_q, QJsonValue()); });
			result = std::move(button);
		} else {
			auto button = object_ptr<PaletteRoundButton>(parent, value->value(), variant);
			button->setClickedCallback([=] { sender(u"click"_q, QJsonValue()); });
			result = std::move(button);
		}
		auto &button = dynamic_cast<ColorableButton&>(*result.data());
		button.setColors(ReadButtonOverrides(node.value(u"colors"_q)));
		button.setRadius(ReadButtonRadius(node.value(u"radius"_q)));
	} else if (type == u"slider"_q) {
		const auto minimum = node.value(u"minimum"_q).toInt();
		const auto maximum = node.value(u"maximum"_q).toInt(255);
		if (minimum >= maximum || minimum < -1000000 || maximum > 1000000) {
			throw std::runtime_error("Invalid slider range.");
		}
		auto slider = object_ptr<PluginSlider>(parent, minimum, maximum,
			[=](int value) { sender(u"slide"_q, value); });
		slider->setAccessibleName(node.value(u"label"_q).toString());
		slider->setPluginValue(node.value(u"value"_q).toInt());
		result = std::move(slider);
	} else if (type == u"input"_q) {
		const auto placeholder = node.value(u"placeholder"_q).toString();
		const auto search = node.value(u"search"_q).toBool();
		const auto multiline = node.value(u"multiline"_q).toBool();
		if (search && multiline) {
			throw std::runtime_error(Tr(
				u"Search fields accept a single line."_q,
				u"Поле поиска принимает одну строку."_q).toStdString());
		}
		auto field = search
			? object_ptr<Ui::InputField>(object_ptr<SearchField>(parent, placeholder, text))
			: object_ptr<Ui::InputField>(
			parent,
			multiline ? st::settingsPluginMultilineInput : st::defaultInputField,
			multiline ? Ui::InputField::Mode::MultiLine : Ui::InputField::Mode::SingleLine,
			rpl::single(placeholder),
			TextWithTags{ text });
		if (multiline) {
			field->setSubmitSettings(Ui::InputField::SubmitSettings::None);
		}
		const auto raw = field.data();
		raw->changes() | rpl::on_next([=] {
			sender(u"change"_q, raw->getLastText());
		}, raw->lifetime());
		result = std::move(field);
	} else if (type == u"switch"_q) {
		const auto style = node.value(u"style"_q).toString(u"checkbox"_q);
		const auto checked = node.value(u"value"_q).toBool();
		if (style == u"toggle"_q) {
			if (text.isEmpty()) {
				auto box = object_ptr<Ui::Checkbox>(
					parent,
					QString(),
					st::defaultCheckbox,
					std::make_unique<Ui::ToggleView>(
						st::settingsPluginSwitch,
						checked));
				box->checkedChanges() | rpl::on_next([=](bool value) {
					sender(u"toggle"_q, value);
				}, box->lifetime());
				result = std::move(box);
			} else {
				const auto value = std::make_shared<rpl::variable<QString>>(text);
				_texts[id] = value;
				auto row = object_ptr<PluginToggleRow>(
					parent,
					value->value(),
					checked,
					[=](bool state) { sender(u"toggle"_q, state); });
				result = std::move(row);
			}
		} else if (style == u"checkbox"_q) {
			auto box = object_ptr<Ui::Checkbox>(parent, text, checked);
			box->checkedChanges() | rpl::on_next([=](bool value) {
				sender(u"toggle"_q, value);
			}, box->lifetime());
			result = std::move(box);
		} else {
			throw std::runtime_error("Switch style must be checkbox or toggle.");
		}
	} else if (type == u"canvas"_q) {
		auto canvas = object_ptr<Canvas>(
			parent,
			style::ConvertScale(std::clamp(node.value(u"height"_q).toInt(), 1, kMaximumCanvasHeight)),
			[=](int x, int y) { sender(u"click"_q, QJsonArray{ x, y }); });
		canvas->setCommands(node.value(u"commands"_q).toArray());
		result = std::move(canvas);
	} else if (type == u"webview"_q) {
		if (!allowWebView) {
			throw std::runtime_error("WebView is only supported in Section and Window.");
		}
		auto webview = object_ptr<PluginWebView>(
			parent,
			node.value(u"html"_q).toString(),
			style::ConvertScale(std::clamp(node.value(u"height"_q).toInt(320), 60, kMaximumCanvasHeight)),
			[=](QJsonValue payload) { sender(u"message"_q, std::move(payload)); });
		result = std::move(webview);
	} else if (type == u"image"_q) {
		constexpr auto kMaximumImageBytes = 16 * 1024 * 1024;
		const auto encoded = node.value(u"data"_q).toString();
		const auto bytes = encoded.isEmpty()
			? QByteArray()
			: QByteArray::fromBase64(encoded.toLatin1());
		auto image = QImage();
		if (bytes.isEmpty()
			|| bytes.size() > kMaximumImageBytes
			|| !image.loadFromData(bytes)
			|| image.isNull()) {
			throw std::runtime_error("Image can't be loaded.");
		}
		result = object_ptr<Picture>(
			parent,
			std::move(image),
			node.value(u"height"_q).toInt());
	} else if (type == u"spacer"_q) {
		auto spacer = object_ptr<Ui::RpWidget>(parent);
		spacer->resize(1, style::ConvertScale(std::clamp(node.value(u"height"_q).toInt(), 0, 1000)));
		result = std::move(spacer);
	} else {
		throw std::runtime_error("Unknown UI node type.");
	}
	if (id.isEmpty() || _nodes.contains(id)) {
		throw std::runtime_error("Invalid or repeated node ID.");
	}
	if (node.contains(u"enabled"_q)) result->setEnabled(node.value(u"enabled"_q).toBool());
	if (node.contains(u"tooltip"_q)) result->setToolTip(node.value(u"tooltip"_q).toString());
	_nodes.emplace(id, result.data());
	return result;
}

void PluginUiTree::update(
		const QString &nodeId,
		const QJsonObject &props,
		bool relayoutParent) {
	const auto node = _nodes.find(nodeId);
	if (node == end(_nodes) || !node->second) {
		throw std::runtime_error("Unknown UI node.");
	}
	const auto widget = node->second.data();
	if (props.contains(u"text"_q)) {
		const auto text = props.value(u"text"_q).toString();
		if (const auto label = dynamic_cast<Ui::FlatLabel*>(widget)) {
			label->setText(text);
		} else if (const auto field = dynamic_cast<Ui::InputField*>(widget)) {
			field->setText(text);
		} else if (const auto box = dynamic_cast<Ui::Checkbox*>(widget)) {
			box->setText(text);
		} else if (const auto value = _texts.find(nodeId);
				value != end(_texts)) {
			*value->second = text;
			if (const auto button = dynamic_cast<PaletteSettingsButton*>(widget)) {
				button->refreshNaturalWidth();
			} else if (const auto toggleRow = dynamic_cast<PluginToggleRow*>(widget)) {
				toggleRow->refreshNaturalWidth();
			}
		}
	}
	if (props.contains(u"enabled"_q)) widget->setEnabled(props.value(u"enabled"_q).toBool());
	if (props.contains(u"tooltip"_q)) widget->setToolTip(props.value(u"tooltip"_q).toString());
	if (const auto button = dynamic_cast<ChoiceButton*>(widget)) {
		if (props.contains(u"detail"_q)) button->setDetail(props.value(u"detail"_q).toString());
		if (props.contains(u"selected"_q)) button->setSelected(props.value(u"selected"_q).toBool());
	}
	if (const auto button = dynamic_cast<ActionRowButton*>(widget)) {
		if (props.contains(u"detail"_q)) button->setDetail(props.value(u"detail"_q).toString());
	}
	if (const auto label = dynamic_cast<PaletteLabel*>(widget)) {
		if (props.contains(u"tone"_q)) label->setTone(props.value(u"tone"_q).toString());
		if (props.contains(u"color"_q)) label->setColor(ReadColor(props.value(u"color"_q)));
	}
	if (const auto dot = dynamic_cast<StatusDot*>(widget)) {
		if (props.contains(u"tone"_q)) dot->setTone(props.value(u"tone"_q).toString());
		if (props.contains(u"color"_q)) dot->setColor(ReadColor(props.value(u"color"_q)));
	}
	if (const auto button = dynamic_cast<ColorableButton*>(widget)) {
		if (props.contains(u"colors"_q)) {
			button->setColors(ReadButtonOverrides(props.value(u"colors"_q)));
		}
		if (props.contains(u"radius"_q)) {
			button->setRadius(ReadButtonRadius(props.value(u"radius"_q)));
		}
	}
	if (const auto card = dynamic_cast<ContentFrame*>(widget)) {
		if (props.contains(u"background"_q)) {
			card->setBackground(ReadColor(props.value(u"background"_q)));
		}
		if (props.contains(u"bordered"_q)) {
			card->setBordered(props.value(u"bordered"_q).toBool());
		}
	}
	if (props.contains(u"value"_q)) {
		if (const auto slider = dynamic_cast<PluginSlider*>(widget)) {
			slider->setPluginValue(props.value(u"value"_q).toInt());
		}
		if (const auto meter = dynamic_cast<Meter*>(widget)) {
			meter->setValue(props.value(u"value"_q).toDouble());
		}
		if (const auto box = dynamic_cast<Ui::Checkbox*>(widget)) {
			box->setChecked(
				props.value(u"value"_q).toBool(),
				Ui::Checkbox::NotifyAboutChange::DontNotify);
		}
		if (const auto toggleRow = dynamic_cast<PluginToggleRow*>(widget)) {
			toggleRow->setPluginValue(props.value(u"value"_q).toBool());
		}
	}
	if (props.contains(u"commands"_q)) {
		if (const auto canvas = dynamic_cast<Canvas*>(widget)) {
			canvas->setCommands(props.value(u"commands"_q).toArray());
		}
	}
	if (const auto webview = dynamic_cast<PluginWebView*>(widget)) {
		if (props.contains(u"html"_q)) {
			webview->setHtml(props.value(u"html"_q).toString());
		}
		if (props.contains(u"message"_q)) {
			webview->postMessage(props.value(u"message"_q));
		}
	}
	// An overlay's parent is the Telegram widget it covers: not ours to lay
	// out, and its size doesn't depend on the overlay.
	const auto parent = relayoutParent ? widget->parentWidget() : nullptr;
	if (props.contains(u"visible"_q)) {
		const auto visible = props.value(u"visible"_q).toBool();
		const auto wrapper = parent ? parent->parentWidget() : nullptr;
		if (const auto wrap = dynamic_cast<Ui::SlideWrap<>*>(wrapper)) {
			wrap->toggle(visible, anim::type::instant);
		} else if (dynamic_cast<Row*>(parent)) {
			widget->setVisible(visible);
		}
	}
	if (const auto rp = dynamic_cast<Ui::RpWidget*>(parent);
			rp && !dynamic_cast<Ui::BoxLayerWidget*>(rp)
			&& (props.contains(u"text"_q)
				|| props.contains(u"detail"_q)
				|| props.contains(u"visible"_q))) {
		// resizeToWidth expects the content width and adds the margins itself.
		rp->resizeToWidth(std::max(rp->widthNoMargins(), 0));
	}
}

void PluginUiTree::AddDialogButtons(
		not_null<Ui::GenericBox*> box,
		object_ptr<Ui::RpWidget> footerAction) {
	const auto action = dynamic_cast<Ui::AbstractButton*>(footerAction.data());
	if (action) {
		footerAction.release();
		box->addButton(object_ptr<Ui::AbstractButton>::fromRaw(action));
	}
	box->addButton(rpl::single(action
		? Tr(u"Cancel"_q, u"Отмена"_q)
		: Tr(u"Close"_q, u"Закрыть"_q)), [=] {
		box->closeBox();
	}, st::settingsPluginDialog);
}

object_ptr<Ui::RpWidget> PluginUiTree::CenterContent(
		QWidget *parent,
		object_ptr<Ui::RpWidget> content,
		int padding,
		int cap) {
	return object_ptr<ContentFrame>(parent, std::move(content), padding,
		style::ConvertScale(std::clamp(cap, 200, 1500)), false);
}

void PluginUiTree::ResizeCanvas(not_null<Ui::RpWidget*> widget, QSize size) {
	const auto canvas = static_cast<Canvas*>(widget.get());
	canvas->setHeight(size.height());
	canvas->resize(size);
	canvas->raise();
}

} // namespace Ovygram
