#include "ovygram/extra_features.h"
#include "ovygram/keyword_match.h"
#include "ovygram/keywords.h"
#include "ui/vertical_list.h"
#include "styles/style_layers.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"
#include "ui/ui_utility.h"
#ifndef OVYGRAM_UI_PREVIEW
#include "settings/settings_common.h"
#endif

#include "ovygram/i18n_rpl.h"
#include "ovygram/time_format.h"
#include "styles/palette.h"
#include "styles/style_boxes.h"
#include "styles/style_chat.h"
#include "styles/style_menu_icons.h"
#include "styles/style_plugin_management.h"
#include "ui/layers/generic_box.h"
#include "ui/painter.h"
#include "ui/rp_widget.h"
#include "ui/style/style_core.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/popup_menu.h"
#include "ui/wrap/vertical_layout.h"

#include <QtCore/QDateTime>
#include <QtGui/QAccessible>
#include <QtGui/QLinearGradient>
#include <QtGui/QPainterPath>

#include <algorithm>
#include <array>

namespace Ovygram {
namespace {

[[nodiscard]] int Px(int value) {
	return style::ConvertScale(value);
}

[[nodiscard]] QString ForwardedStyleName(ForwardedDateStyle style) {
	switch (style) {
	case ForwardedDateStyle::InlineDot:
		return Tr(u"Inline with dot", u"В одну строку через точку");
	case ForwardedDateStyle::TwoLines:
		return Tr(u"Two lines (header and date)", u"Две строки (шапка и дата)");
	case ForwardedDateStyle::CompactArrow:
		return Tr(u"Compact with arrow", u"Компактный со стрелкой");
	case ForwardedDateStyle::HeaderBadge:
		return Tr(u"Header with badge", u"Шапка с бейджем");
	case ForwardedDateStyle::BottomMeta:
		return Tr(u"Bottom next to time", u"Внизу рядом со временем");
	}
	return {};
}

QString FeatureHelp(ExtraFeature feature) {
	switch (feature) {
	case ExtraFeature::ShowSettingsCategories:
		return Tr(u"Group extra features by category. Turn this off to see all settings in one list.",
			u"Включите, чтобы разделить дополнительные функции по категориям. Выключите, чтобы видеть все настройки одним списком.");
	case ExtraFeature::FastPreview:
		return Tr(u"Open the chat preview after 220 ms instead of one second.",
			u"Предпросмотр чата откроется через 220 мс вместо одной секунды.");
	case ExtraFeature::Mutual:
		return Tr(u"Show a label in the profile when you and the other person have saved each other as contacts.",
			u"Отметка в профиле появится, если вы и собеседник добавили друг друга в контакты.");
	case ExtraFeature::LocalDrafts:
		return Tr(u"Keep a nonempty draft on this computer when a new draft arrives from another device.",
			u"Сохранить непустой черновик на этом компьютере при получении черновика с другого устройства.");
	case ExtraFeature::ForwardFromAccount:
		return Tr(u"Choose a different account when forwarding messages.",
			u"При пересылке сообщений можно будет выбрать другой аккаунт.");
	case ExtraFeature::NoPreview:
		return Tr(u"Keep links in the message without automatically loading a preview.",
			u"Ссылки останутся в сообщении без автоматической загрузки предпросмотра.");
	case ExtraFeature::ReviewRecording:
		return Tr(u"Review a voice or video note before sending it.",
			u"После записи можно будет прослушать голосовое сообщение или посмотреть кружок перед отправкой.");
	case ExtraFeature::PollResults:
		return Tr(u"Show available poll results before choosing an answer.",
			u"Показать доступные результаты опроса до выбора ответа.");
	case ExtraFeature::ConfirmVotes:
		return Tr(u"Ask for confirmation before voting in quizzes and polls that don’t allow you to change your vote.",
			u"В викторинах и опросах, где нельзя изменить ответ, перед отправкой появится запрос подтверждения.");
	case ExtraFeature::HidePaid:
		return Tr(u"Hide the paid reaction button and the number of paid reactions in channels.",
			u"В каналах будут скрыты кнопка платной реакции и счётчик таких реакций.");
	case ExtraFeature::TimestampSeconds:
		return Tr(u"Include seconds in message timestamps, for example 12:34:56.",
			u"Время сообщения будет включать секунды, например 12:34:56.");
	case ExtraFeature::PauseRound:
		return Tr(u"Pause video notes when you finish seeking. Voice messages and music are unaffected.",
			u"После перемотки кружок останется на паузе. Голосовые сообщения и музыка продолжат играть как обычно.");
	case ExtraFeature::ShowBandwidth:
		return Tr(u"Show estimated outgoing bandwidth in kbps during supported calls.",
			u"Во время звонка рядом с длительностью появится оценка исходящей скорости в кбит/с, если она доступна.");
	case ExtraFeature::FastDownload:
		return Tr(u"Request more file parts in parallel at the start of a download. Speed depends on the connection.",
			u"В начале скачивания клиент запросит больше частей файла одновременно. Скорость зависит от соединения.");
	case ExtraFeature::FastUpload:
		return Tr(u"Shorten the interval between upload requests. Speed depends on the connection.",
			u"Сократить паузу между запросами при отправке файлов. Скорость зависит от соединения.");
	case ExtraFeature::HideFromCapture:
		return Tr(u"Ask the operating system to hide this window in screen captures.",
			u"Попросить операционную систему скрывать окно при записи экрана и на скриншотах.");
	case ExtraFeature::LinkDestinations:
		return Tr(u"Check where a suspicious link leads before opening it.",
			u"Перед открытием подозрительной ссылки можно будет проверить адрес перехода.");
	case ExtraFeature::SaveProtectedMedia:
		return Tr(u"Only copy content with the owner's permission.",
			u"Копируйте материалы только с разрешения владельца.");
	default: Unexpected("Feature has a separate editor.");
	}
}

class SplitToggleButton final : public Ui::SettingsButton {
public:
	SplitToggleButton(QWidget *parent, const style::SettingsButton &st)
	: Ui::SettingsButton(parent, nullptr, st) {
	}

	void setChecked(bool checked) {
		if (_checked != checked) {
			_checked = checked;
			accessibilityStateChanged({ .checked = true });
		}
	}

	QString accessibilityName() override {
		return accessibleName();
	}

	Ui::AccessibilityState accessibilityState() const override {
		return { .checkable = true, .checked = _checked };
	}

#if QT_VERSION >= QT_VERSION_CHECK(6, 11, 0) || defined(QT_ACCESSIBLE_SWITCH_ROLE)
	QAccessible::Role accessibilityRole() override {
		return QAccessible::Role::Switch;
	}
#endif

private:
	bool _checked = false;
};

class SplitToggleRow final : public Ui::RpWidget {
public:
	SplitToggleRow(
		QWidget *parent,
		rpl::producer<QString> title,
		rpl::producer<QString> subtitle,
		rpl::producer<bool> toggled,
		Fn<void()> onRowClick,
		Fn<void(bool)> onToggle,
		QString toggleLabel);

protected:
	int resizeGetHeight(int newWidth) override;

private:
	not_null<Ui::SettingsButton*> _main;
	not_null<Ui::FlatLabel*> _subtitle;
	not_null<Ui::RpWidget*> _separator;
	not_null<SplitToggleButton*> _toggle;
	Ui::ToggleView _toggleView;
	not_null<Ui::RpWidget*> _toggleCanvas;
	bool _checked = false;
};

SplitToggleRow::SplitToggleRow(
	QWidget *parent,
	rpl::producer<QString> title,
	rpl::producer<QString> subtitle,
	rpl::producer<bool> toggled,
	Fn<void()> onRowClick,
	Fn<void(bool)> onToggle,
	QString toggleLabel)
: Ui::RpWidget(parent)
, _main(Ui::CreateChild<Ui::SettingsButton>(
	this,
	std::move(title),
	st::settingsPluginSettingRow))
, _subtitle(Ui::CreateChild<Ui::FlatLabel>(
	_main.get(),
	std::move(subtitle),
	st::ovygramMessageInfoCaption))
, _separator(Ui::CreateChild<Ui::RpWidget>(this))
, _toggle(Ui::CreateChild<SplitToggleButton>(
	this,
	st::settingsPluginSettingRow))
, _toggleView(
	st::settingsPluginSwitch,
	false,
	[this] { _toggleCanvas->update(); })
, _toggleCanvas(Ui::CreateChild<Ui::RpWidget>(_toggle.get())) {
	_main->setAllowTextLines();
	_toggle->setAccessibleName(toggleLabel);
	if (_subtitle->accessibilityName().isEmpty()) {
		_subtitle->hide();
	}
	_main->addClickHandler(std::move(onRowClick));

	_subtitle->setAttribute(Qt::WA_TransparentForMouseEvents);

	_separator->paintRequest() | rpl::on_next([this] {
		auto p = QPainter(_separator.get());
		auto color = st::windowSubTextFg->c;
		color.setAlphaF(0.22);
		p.fillRect(_separator->rect(), color);
	}, _separator->lifetime());

	_toggleCanvas->setAttribute(Qt::WA_TransparentForMouseEvents);
	_toggleCanvas->resize(_toggleView.getSize());
	_toggleCanvas->paintRequest() | rpl::on_next([this] {
		auto p = QPainter(_toggleCanvas.get());
		_toggleView.paint(p, 0, 0, _toggleCanvas->width());
	}, _toggleCanvas->lifetime());

	std::move(toggled) | rpl::on_next([this](bool value) {
		_checked = value;
		_toggle->setChecked(value);
		_toggleView.setChecked(value, anim::type::normal);
	}, lifetime());
	_toggleView.finishAnimating();

	_toggle->addClickHandler([this, onToggle = std::move(onToggle)] {
		if (onToggle) {
			onToggle(!_checked);
		}
	});
}

int SplitToggleRow::resizeGetHeight(int newWidth) {
	const auto &st = st::settingsPluginSettingRow;
	const auto toggleW = std::min(
		newWidth,
		_toggleCanvas->width() + st.toggleSkip + Px(14));
	const auto mainW = std::max(0, newWidth - toggleW);
	if (!_subtitle->isHidden()) {
		const auto available = std::max(1, mainW - st.padding.left() - st.padding.right());
		_subtitle->resizeToWidth(available);
		_main->setPaddingOverride(style::margins(
			st.padding.left(),
			st.padding.top() - Px(2),
			st.padding.right(),
			st.padding.bottom() + std::max(Px(16), _subtitle->height())));
	}
	_main->resizeToWidth(mainW);
	_main->moveToLeft(0, 0, newWidth);
	const auto h = _main->height();
	_subtitle->moveToLeft(
		st.padding.left(),
		h - _subtitle->height() - Px(7),
		mainW);

	const auto sepH = std::max(Px(16), h - Px(20));
	_separator->setGeometry(
		mainW - st::lineWidth,
		(h - sepH) / 2,
		st::lineWidth,
		sepH);

	_toggle->setGeometry(mainW, 0, toggleW, h);
	_toggleCanvas->move(
		std::max(0, toggleW - st.toggleSkip - _toggleCanvas->width()),
		(h - _toggleCanvas->height()) / 2);
	return h;
}

class ForwardedDatePreview final : public Ui::RpWidget {
public:
	ForwardedDatePreview(
		QWidget *parent,
		rpl::producer<ForwardedDateOptions> options,
		rpl::producer<bool> withSeconds);

protected:
	int resizeGetHeight(int newWidth) override;
	void paintEvent(QPaintEvent *e) override;

private:
	struct SampleMessage {
		bool out = false;
		QString sender;
		QString initial;
		QString text;
		QDateTime originalDate;
		QTime sentTime;
	};

	[[nodiscard]] std::array<SampleMessage, 2> samples() const;
	[[nodiscard]] QSize measureBubble(
		const SampleMessage &msg,
		int maxBubbleWidth) const;
	void paintBubble(
		QPainter &p,
		const SampleMessage &msg,
		QRect rect) const;

	ForwardedDateOptions _options;
	bool _withSeconds = false;
};

ForwardedDatePreview::ForwardedDatePreview(
	QWidget *parent,
	rpl::producer<ForwardedDateOptions> options,
	rpl::producer<bool> withSeconds)
: Ui::RpWidget(parent) {
	std::move(options) | rpl::on_next([this](ForwardedDateOptions value) {
		_options = value;
		resizeToWidth(width());
		update();
	}, lifetime());
	std::move(withSeconds) | rpl::on_next([this](bool value) {
		_withSeconds = value;
		resizeToWidth(width());
		update();
	}, lifetime());
	style::PaletteChanged() | rpl::on_next([this] {
		update();
	}, lifetime());
}

std::array<ForwardedDatePreview::SampleMessage, 2> ForwardedDatePreview::samples() const {
	const auto today = QDate::currentDate();
	return {{
		{
			.out = false,
			.sender = u"User"_q,
			.initial = u"U"_q,
			.text = Tr(
				u"Check this build, the bug is fixed",
				u"Посмотри этот билд, там поправили баг"),
			.originalDate = QDateTime(today.addDays(-2), QTime(21, 39, 43)),
			.sentTime = QTime(22, 41, 12),
		},
		{
			.out = true,
			.sender = u"User"_q,
			.initial = u"U"_q,
			.text = Tr(u"Got it", u"Ок, принял"),
			.originalDate = QDateTime(today, QTime(22, 5, 17)),
			.sentTime = QTime(22, 42, 5),
		},
	}};
}

QSize ForwardedDatePreview::measureBubble(
		const SampleMessage &msg,
		int maxBubbleWidth) const {
	const auto pad = st::msgPadding;
	const auto fwdFont = st::msgServiceFont;
	const auto dateFont = st::msgDateFont;
	const auto bodyFont = st::msgFont;
	const auto avaSize = Px(15);
	const auto avaGap = Px(4);
	const auto arrowW = st::historyReplyForward.icon.width() + Px(4);
	const auto fwdPrefix = Tr(u"Forwarded from ", u"Переслано от ");
	const auto origDate = FormatForwardedDate(
		msg.originalDate,
		_withSeconds,
		_options.alwaysFull);
	const auto sentText = FormatTime(msg.sentTime, _withSeconds);

	auto headerWidth = 0;
	auto headerHeight = fwdFont->height;
	const auto availContent = std::max(Px(80), maxBubbleWidth - pad.left() - pad.right());

	switch (_options.style) {
	case ForwardedDateStyle::InlineDot: {
		headerWidth = fwdFont->width(fwdPrefix)
			+ avaSize + avaGap
			+ fwdFont->width(msg.sender)
			+ fwdFont->width(u" \u00B7 "_q)
			+ dateFont->width(origDate);
		if (headerWidth > availContent) {
			headerHeight = fwdFont->height + dateFont->height + Px(1);
		}
		break;
	}
	case ForwardedDateStyle::TwoLines: {
		const auto line1 = fwdFont->width(fwdPrefix) + avaSize + avaGap + fwdFont->width(msg.sender);
		headerWidth = std::max(line1, dateFont->width(origDate));
		headerHeight = fwdFont->height + dateFont->height + Px(2);
		break;
	}
	case ForwardedDateStyle::CompactArrow: {
		const auto line1 = avaSize + avaGap + fwdFont->width(msg.sender);
		headerWidth = std::max(line1, arrowW + dateFont->width(origDate));
		headerHeight = fwdFont->height + dateFont->height + Px(2);
		break;
	}
	case ForwardedDateStyle::HeaderBadge: {
		const auto line1 = fwdFont->width(fwdPrefix) + avaSize + avaGap + fwdFont->width(msg.sender);
		const auto badgeW = arrowW + dateFont->width(origDate) + Px(12);
		const auto badgeH = dateFont->height + Px(2);
		const auto gap = Px(6);
		if (line1 + gap + badgeW <= availContent) {
			headerWidth = line1 + gap + badgeW;
			headerHeight = std::max(fwdFont->height, badgeH);
		} else {
			headerWidth = std::max(line1, badgeW);
			headerHeight = fwdFont->height + badgeH + Px(3);
		}
		break;
	}
	case ForwardedDateStyle::BottomMeta: {
		headerWidth = fwdFont->width(fwdPrefix) + avaSize + avaGap + fwdFont->width(msg.sender);
		headerHeight = fwdFont->height;
		break;
	}
	}

	const auto checksW = msg.out ? Px(14) : 0;
	auto metaWidth = dateFont->width(sentText) + checksW;
	if (_options.style == ForwardedDateStyle::BottomMeta) {
		metaWidth += arrowW + dateFont->width(origDate + u" \u00B7 "_q);
	}
	const auto bodyTextW = bodyFont->width(msg.text);
	const auto bodyGap = Px(10);
	const auto oneLineBody = (bodyTextW + bodyGap + metaWidth <= availContent);
	const auto bodyRowW = oneLineBody
		? (bodyTextW + bodyGap + metaWidth)
		: std::max(std::min(bodyTextW, availContent), metaWidth);
	const auto bodyHeight = oneLineBody
		? std::max(bodyFont->height, dateFont->height)
		: (bodyFont->height + dateFont->height + Px(2));

	const auto contentW = std::min(availContent, std::max(headerWidth, bodyRowW));
	return {
		contentW + pad.left() + pad.right(),
		pad.top() + headerHeight + Px(3) + bodyHeight + pad.bottom(),
	};
}

int ForwardedDatePreview::resizeGetHeight(int newWidth) {
	if (newWidth <= 0) {
		return Px(160);
	}
	const auto stagePad = Px(12);
	const auto maxBubbleW = std::max(Px(160), newWidth - 2 * stagePad - Px(18));
	const auto list = samples();
	const auto h1 = measureBubble(list[0], maxBubbleW).height();
	const auto h2 = measureBubble(list[1], maxBubbleW).height();
	return stagePad + h1 + Px(8) + h2 + stagePad;
}

void ForwardedDatePreview::paintBubble(
		QPainter &p,
		const SampleMessage &msg,
		QRect rect) const {
	const auto pad = st::msgPadding;
	const auto bg = msg.out ? st::msgOutBg->c : st::msgInBg->c;
	const auto shadow = msg.out ? st::msgOutShadow->c : st::msgInShadow->c;
	const auto serviceFg = msg.out ? st::msgOutServiceFg->c : st::msgInServiceFg->c;
	const auto dateFg = msg.out ? st::msgOutDateFg->c : st::msgInDateFg->c;
	const auto bodyFg = msg.out ? st::historyTextOutFg->c : st::historyTextInFg->c;
	const auto radius = Px(12);

	{
		auto hq = PainterHighQualityEnabler(p);
		p.setPen(Qt::NoPen);
		p.setBrush(shadow);
		p.drawRoundedRect(rect.translated(0, Px(1)), radius, radius);
		p.setBrush(bg);
		p.drawRoundedRect(rect, radius, radius);
	}

	const auto content = rect.marginsRemoved(pad);
	const auto fwdFont = st::msgServiceFont;
	const auto dateFont = st::msgDateFont;
	const auto bodyFont = st::msgFont;
	const auto avaSize = Px(15);
	const auto avaGap = Px(4);
	const auto &arrow = st::historyReplyForward.icon;
	const auto arrowW = arrow.width() + Px(4);
	const auto fwdPrefix = Tr(u"Forwarded from ", u"Переслано от ");
	const auto origDate = FormatForwardedDate(
		msg.originalDate,
		_withSeconds,
		_options.alwaysFull);
	const auto sentText = FormatTime(msg.sentTime, _withSeconds);

	const auto drawAvatar = [&](int x, int centerY) {
		auto hq = PainterHighQualityEnabler(p);
		const auto avaRect = QRect(x, centerY - avaSize / 2, avaSize, avaSize);
		auto grad = QLinearGradient(avaRect.topLeft(), avaRect.bottomRight());
		grad.setColorAt(0., QColor(0xE0, 0x83, 0x2B));
		grad.setColorAt(1., QColor(0xA6, 0x4A, 0x17));
		p.setPen(Qt::NoPen);
		p.setBrush(grad);
		p.drawEllipse(avaRect);
		auto initFont = dateFont->f;
		initFont.setPixelSize(std::max(8, Px(9)));
		initFont.setWeight(QFont::DemiBold);
		p.setFont(initFont);
		p.setPen(Qt::white);
		p.drawText(avaRect, Qt::AlignCenter, msg.initial);
	};

	auto y = content.y();
	const auto x0 = content.x();
	const auto availW = content.width();

	const auto drawSenderRow = [&](bool withPrefix) {
		auto cx = x0;
		p.setFont(fwdFont);
		p.setPen(serviceFg);
		if (withPrefix) {
			Ui::DrawTextLeft(p, cx, y, width(), fwdPrefix);
			cx += fwdFont->width(fwdPrefix);
		}
		drawAvatar(cx, y + fwdFont->height / 2);
		cx += avaSize + avaGap;
		p.setFont(fwdFont);
		p.setPen(serviceFg);
		Ui::DrawTextLeft(p, cx, y, width(), msg.sender);
		cx += fwdFont->width(msg.sender);
		return cx;
	};

	switch (_options.style) {
	case ForwardedDateStyle::InlineDot: {
		const auto endX = drawSenderRow(true);
		const auto dotText = u" \u00B7 "_q;
		const auto dotW = fwdFont->width(dotText);
		const auto dateW = dateFont->width(origDate);
		if (endX + dotW + dateW <= x0 + availW) {
			p.setFont(fwdFont);
			p.setPen(dateFg);
			Ui::DrawTextLeft(p, endX, y, width(), dotText);
			p.setFont(dateFont);
			Ui::DrawTextLeft(
				p,
				endX + dotW,
				y + (fwdFont->height - dateFont->height) / 2,
				width(),
				origDate);
			y += fwdFont->height;
		} else {
			y += fwdFont->height + Px(1);
			p.setFont(dateFont);
			p.setPen(dateFg);
			Ui::DrawTextLeft(p, x0, y, width(), dateFont->elided(origDate, availW));
			y += dateFont->height;
		}
		break;
	}
	case ForwardedDateStyle::TwoLines: {
		drawSenderRow(true);
		y += fwdFont->height + Px(1);
		p.setFont(dateFont);
		p.setPen(dateFg);
		Ui::DrawTextLeft(p, x0, y, width(), dateFont->elided(origDate, availW));
		y += dateFont->height + Px(1);
		break;
	}
	case ForwardedDateStyle::CompactArrow: {
		drawSenderRow(false);
		y += fwdFont->height + Px(1);
		auto color = serviceFg;
		color.setAlphaF(color.alphaF() * 0.88);
		arrow.paint(p, x0, y + (dateFont->height - arrow.height()) / 2, width(), color);
		p.setFont(dateFont);
		p.setPen(color);
		Ui::DrawTextLeft(
			p,
			x0 + arrowW,
			y,
			width(),
			dateFont->elided(origDate, std::max(0, availW - arrowW)));
		y += dateFont->height + Px(1);
		break;
	}
	case ForwardedDateStyle::HeaderBadge: {
		const auto endX = drawSenderRow(true);
		const auto padX = Px(6);
		const auto badgeW = arrowW + dateFont->width(origDate) + 2 * padX;
		const auto badgeH = dateFont->height + Px(2);
		const auto gap = Px(6);
		const auto inlineFits = (endX + gap + badgeW <= x0 + availW);
		const auto bx = inlineFits ? (endX + gap) : x0;
		const auto by = inlineFits
			? (y + (fwdFont->height - badgeH) / 2)
			: (y + fwdFont->height + Px(2));
		const auto drawW = std::min(badgeW, std::max(0, x0 + availW - bx));
		if (drawW > 2 * padX) {
			auto fill = serviceFg;
			fill.setAlphaF(fill.alphaF() * 0.14);
			{
				auto hq = PainterHighQualityEnabler(p);
				p.setPen(Qt::NoPen);
				p.setBrush(fill);
				p.drawRoundedRect(QRect(bx, by, drawW, badgeH), Px(5), Px(5));
			}
			arrow.paint(p, bx + padX, by + (badgeH - arrow.height()) / 2, width(), serviceFg);
			p.setFont(dateFont);
			p.setPen(serviceFg);
			Ui::DrawTextLeft(
				p,
				bx + padX + arrowW,
				by + (badgeH - dateFont->height) / 2,
				width(),
				dateFont->elided(origDate, std::max(0, drawW - 2 * padX - arrowW)));
		}
		y += inlineFits ? std::max(fwdFont->height, badgeH) : (fwdFont->height + badgeH + Px(3));
		break;
	}
	case ForwardedDateStyle::BottomMeta: {
		drawSenderRow(true);
		y += fwdFont->height;
		break;
	}
	}

	y += Px(3);
	const auto checksW = msg.out ? Px(14) : 0;
	const auto bottomOrigW = (_options.style == ForwardedDateStyle::BottomMeta)
		? (arrowW + dateFont->width(origDate + u" \u00B7 "_q))
		: 0;
	const auto sentW = dateFont->width(sentText);
	const auto metaW = bottomOrigW + sentW + checksW;
	const auto bodyW = bodyFont->width(msg.text);
	const auto oneLine = (bodyW + Px(10) + metaW <= availW);

	p.setFont(bodyFont);
	p.setPen(bodyFg);
	Ui::DrawTextLeft(p, x0, y, width(), bodyFont->elided(msg.text, availW));

	const auto metaY = oneLine
		? (y + bodyFont->height - dateFont->height)
		: (y + bodyFont->height + Px(2));
	auto mx = x0 + availW - metaW;
	if (_options.style == ForwardedDateStyle::BottomMeta) {
		arrow.paint(p, mx, metaY + (dateFont->height - arrow.height()) / 2, width(), dateFg);
		mx += arrowW;
		p.setFont(dateFont);
		p.setPen(dateFg);
		const auto prefix = origDate + u" \u00B7 "_q;
		Ui::DrawTextLeft(p, mx, metaY, width(), prefix);
		mx += dateFont->width(prefix);
	}
	p.setFont(dateFont);
	p.setPen(dateFg);
	Ui::DrawTextLeft(p, mx, metaY, width(), sentText);
	if (msg.out) {
		mx += sentW + Px(3);
		auto hq = PainterHighQualityEnabler(p);
		auto pen = QPen(serviceFg, std::max(1.2, Px(12) / 10.0), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
		p.setPen(pen);
		const auto cy = metaY + dateFont->height / 2 + Px(1);
		auto drawCheck = [&](int ox) {
			auto path = QPainterPath();
			path.moveTo(ox, cy);
			path.lineTo(ox + Px(3), cy + Px(3));
			path.lineTo(ox + Px(8), cy - Px(3));
			p.drawPath(path);
		};
		drawCheck(mx);
		drawCheck(mx + Px(4));
	}
}

void ForwardedDatePreview::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	const auto full = rect();
	const auto dark = (st::windowBg->c.lightness() < 128);
	const auto radius = Px(10);

	{
		auto hq = PainterHighQualityEnabler(p);
		auto clip = QPainterPath();
		clip.addRoundedRect(full, radius, radius);
		p.setClipPath(clip);

		auto grad = QLinearGradient(full.topLeft(), full.bottomRight());
		if (dark) {
			grad.setColorAt(0., QColor(0x16, 0x24, 0x34));
			grad.setColorAt(1., QColor(0x0E, 0x16, 0x21));
		} else {
			grad.setColorAt(0., QColor(0xDB, 0xEA, 0xD3));
			grad.setColorAt(1., QColor(0xC3, 0xDD, 0xC6));
		}
		p.fillRect(full, grad);

		// Subtle Telegram-style wallpaper motif.
		auto dotColor = dark ? QColor(255, 255, 255, 11) : QColor(42, 85, 58, 16);
		p.setPen(QPen(dotColor, 1.2));
		p.setBrush(Qt::NoBrush);
		const auto step = Px(34);
		for (auto row = 0; row * step < full.height() + step; ++row) {
			for (auto col = 0; col * step < full.width() + step; ++col) {
				const auto cx = col * step + ((row % 2) ? step / 2 : 0);
				const auto cy = row * step + Px(10);
				if ((row + col) % 3 == 0) {
					p.drawEllipse(QPoint(cx, cy), Px(5), Px(5));
				} else if ((row + col) % 3 == 1) {
					p.drawRoundedRect(QRect(cx - Px(5), cy - Px(4), Px(10), Px(8)), Px(3), Px(3));
				} else {
					p.drawLine(cx - Px(4), cy, cx + Px(4), cy);
					p.drawLine(cx, cy - Px(4), cx, cy + Px(4));
				}
			}
		}
	}

	const auto stagePad = Px(12);
	const auto maxBubbleW = std::max(Px(160), full.width() - 2 * stagePad - Px(18));
	const auto list = samples();

	const auto s1 = measureBubble(list[0], maxBubbleW);
	const auto r1 = QRect(stagePad, stagePad, s1.width(), s1.height());
	paintBubble(p, list[0], r1);

	const auto s2 = measureBubble(list[1], maxBubbleW);
	const auto r2 = QRect(
		full.width() - stagePad - s2.width(),
		r1.bottom() + Px(8) + 1,
		s2.width(),
		s2.height());
	paintBubble(p, list[1], r2);

	{
		auto hq = PainterHighQualityEnabler(p);
		auto border = st::windowSubTextFg->c;
		border.setAlphaF(dark ? 0.14 : 0.18);
		p.setPen(QPen(border, st::lineWidth));
		p.setBrush(Qt::NoBrush);
		p.drawRoundedRect(full.adjusted(0, 0, -1, -1), radius, radius);
	}
}

} // namespace

void BuildForwardedDateSettingsBox(
		not_null<Ui::GenericBox*> box,
		rpl::producer<ForwardedDateOptions> optionsValue,
		Fn<void(ForwardedDateOptions)> setOptions,
		rpl::producer<bool> secondsValue) {
	box->setWidth(Px(430));
	box->setTitle(TrValue(
		u"Original date on forwarded messages"_q,
		u"Дата пересланного сообщения"_q));

	const auto current = box->lifetime().make_state<rpl::variable<ForwardedDateOptions>>(
		std::move(optionsValue));

	box->addRow(
		object_ptr<ForwardedDatePreview>(
			box,
			current->value(),
			std::move(secondsValue)),
		style::margins(Px(16), Px(4), Px(16), Px(12)));

	box->addRow(
		object_ptr<Ui::FlatLabel>(
			box,
			TrValue(u"Display style"_q, u"Оформление"_q),
			st::settingsPluginSectionTitle),
		style::margins(Px(16), Px(2), Px(16), Px(6)));

	const auto group = std::make_shared<Ui::RadiobuttonGroup>(
		int(current->current().style));

	constexpr auto kStyles = std::array{
		ForwardedDateStyle::InlineDot,
		ForwardedDateStyle::TwoLines,
		ForwardedDateStyle::CompactArrow,
		ForwardedDateStyle::HeaderBadge,
		ForwardedDateStyle::BottomMeta,
	};
	for (const auto style : kStyles) {
		box->addRow(
			object_ptr<Ui::Radiobutton>(
				box,
				group,
				int(style),
				ForwardedStyleName(style),
				st::defaultBoxCheckbox),
			style::margins(Px(16), Px(4), Px(16), Px(4)));
	}

	group->setChangedCallback([=](int value) {
		auto next = current->current();
		next.style = ForwardedDateStyle(value);
		if (setOptions) {
			setOptions(next);
		}
	});

	const auto alwaysFull = box->addRow(
		object_ptr<Ui::Checkbox>(
			box,
			Tr(u"Always show full date"_q, u"Всегда показывать полную дату"_q),
			current->current().alwaysFull,
			st::defaultBoxCheckbox),
		style::margins(Px(16), Px(12), Px(16), Px(8)));

	alwaysFull->checkedChanges() | rpl::on_next([=](bool checked) {
		auto next = current->current();
		next.alwaysFull = checked;
		if (setOptions) {
			setOptions(next);
		}
	}, alwaysFull->lifetime());

	box->addButton(TrValue(u"Done"_q, u"Готово"_q), [=] {
		box->closeBox();
	});
}

rpl::producer<QString> FeaturePageTitle(FeaturePage page) {
	switch (page) {
	case FeaturePage::Chats: return TrValue(u"Chats"_q, u"Чаты"_q);
	case FeaturePage::Appearance: return TrValue(u"Appearance"_q, u"Оформление"_q);
	case FeaturePage::Keywords: return TrValue(u"Keyword alerts"_q, u"Ключевые слова"_q);
	case FeaturePage::Privacy: return TrValue(u"Privacy"_q, u"Конфиденциальность"_q);
	}
	Unexpected("Unknown extra features page.");
}

void BuildFeatureMenu(
		not_null<Ui::VerticalLayout*> layout,
		bool categorized,
		Fn<void(FeaturePage)> navigate,
		Fn<void(FeaturePage)> fill) {
	const auto add = [&](FeaturePage page, const style::icon &icon) {
		if (!categorized && page != FeaturePage::Keywords) {
			fill(page);
			return;
		}
#ifdef OVYGRAM_UI_PREVIEW
		// The standalone preview does not link the session settings controller.
		const auto button = layout->add(object_ptr<Ui::SettingsButton>(
			layout, FeaturePageTitle(page), st::settingsButton));
		button->setAllowTextLines();
		const auto image = Ui::CreateChild<Ui::RpWidget>(button);
		image->setAttribute(Qt::WA_TransparentForMouseEvents);
		image->resize(icon.size());
		button->sizeValue() | rpl::on_next([=](QSize size) {
			image->moveToLeft(st::settingsButton.iconLeft,
				(size.height() - image->height()) / 2, size.width());
		}, image->lifetime());
		image->paintRequest() | rpl::on_next([=, &icon] {
			auto painter = QPainter(image);
			icon.paint(painter, 0, 0, image->width());
		}, image->lifetime());
#else
		const auto button = Settings::AddButtonWithIcon(
			layout, FeaturePageTitle(page), st::settingsButton, { &icon });
#endif
		button->addClickHandler([=] { navigate(page); });
	};
	add(FeaturePage::Appearance, st::menuIconPalette);
	add(FeaturePage::Chats, st::menuIconChatBubble);
	add(FeaturePage::Privacy, st::menuIconLock);
	if (!categorized) {
		Ui::AddDivider(layout);
	}
	add(FeaturePage::Keywords, st::menuIconNotifications);
}

void Keywords::BuildPage(
		not_null<Ui::VerticalLayout*> layout,
		rpl::producer<bool> enabled,
		Fn<void(bool)> setEnabled,
		rpl::producer<QJsonObject> rules,
		Fn<void(QString, QJsonObject)> edit,
		Fn<void(QString, bool)> toggle) {
	const auto master = layout->add(object_ptr<Ui::SettingsButton>(layout,
		TrValue(u"Enable alerts for this account"_q, u"Уведомления для этого аккаунта"_q),
		st::settingsPluginSettingRow));
	master->setAllowTextLines();
	master->toggleOn(std::move(enabled));
	master->toggledChanges() | rpl::on_next(std::move(setEnabled), master->lifetime());
	Ui::AddDividerText(layout, TrValue(
		u"Turn off alerts to pause all rules. Your words and delivery settings will be kept."_q,
		u"Выключите уведомления, чтобы приостановить все правила. Слова и способы доставки сохранятся."_q),
		st::settingsPluginSectionMargin);
	layout->add(object_ptr<Ui::FlatLabel>(layout,
		TrValue(u"Rules"_q, u"Правила"_q), st::settingsPluginSectionTitle),
		st::settingsPluginSectionMargin);

	const auto data = layout->lifetime().make_state<rpl::variable<QJsonObject>>(std::move(rules));
	const auto list = layout->add(object_ptr<Ui::VerticalLayout>(layout));
	// Keep rows and scroll position intact when toggling individual rules.
	data->value() | rpl::map([](const QJsonObject &rules) {
		auto rows = QJsonObject();
		for (auto i = rules.begin(); i != rules.end(); ++i) {
			auto rule = i.value().toObject();
			rule.remove("enabled");
			rows.insert(i.key(), rule);
		}
		return rows;
	}) | rpl::distinct_until_changed() | rpl::on_next([=](const QJsonObject &rows) {
		list->clear();
		if (rows.size() < MaxRules) {
			list->add(object_ptr<Ui::SettingsButton>(list,
				TrValue(u"Add rule"_q, u"Добавить правило"_q),
				st::settingsPluginSave))->addClickHandler([=] { edit({}, {}); });
		}
		if (rows.isEmpty()) {
			list->add(object_ptr<Ui::FlatLabel>(list, TrValue(
				u"Add a word, phrase or regular expression to match incoming messages."_q,
				u"Добавьте слово, фразу или регулярное выражение для поиска во входящих сообщениях."_q),
				st::boxLabel), st::settingsPluginTextMargin);
		}
		for (auto i = rows.begin(); i != rows.end(); ++i) {
			const auto id = i.key();
			const auto rule = i.value().toObject();
			const auto pattern = PatternSummary(rule);
			const auto destination = [&] {
				auto base = [&] {
					switch (rule.value("mode").toInt()) {
					case 1: return Tr(u"Saved Messages", u"Избранное");
					case 2: {
						const auto recipient = rule.value("recipient").toString();
						return Tr(u"Chat · %1", u"Чат · %1").arg(recipient);
					}
					default: return Tr(u"Normal notification", u"Обычное уведомление");
					}
				}();
				if (const auto scope = ChatScopeSummary(rule); !scope.isEmpty()) {
					base += u" · "_q + scope;
				}
				return rpl::single(base);
			};
			list->add(object_ptr<SplitToggleRow>(list,
				rpl::single(pattern),
				destination(),
				data->value() | rpl::map([=](const QJsonObject &rules) {
					return rules.value(id).toObject().value("enabled").toBool();
				}) | rpl::distinct_until_changed(),
				[=] { edit(id, data->current().value(id).toObject()); },
				[=](bool checked) { toggle(id, checked); },
				Tr(u"Toggle rule %1", u"Переключить правило %1").arg(pattern)));
		}
		list->resizeToWidth(list->widthNoMargins());
	}, list->lifetime());
}

void BuildExtraFeatures(
		FeaturePage page,
		not_null<Ui::VerticalLayout*> layout,
		bool categorized,
		bool captureSupported,
		Fn<rpl::producer<bool>(ExtraFeature)> value,
		Fn<void(ExtraFeature, bool)> set,
		Fn<void(Fn<void(not_null<Ui::GenericBox*>)>)> open,
		Fn<rpl::producer<ForwardedDateOptions>()> forwardedDateOptions,
		Fn<void(ForwardedDateOptions)> setForwardedDateOptions,
		Fn<void()> fillKeywords) {
	const auto details = [=](ExtraFeature feature, QString en, QString ru) {
		open([=](not_null<Ui::GenericBox*> box) {
			box->setWidth(Px(440));
			box->setTitle(TrValue(en, ru));
			box->addRow(object_ptr<Ui::FlatLabel>(box, FeatureHelp(feature), st::boxLabel));
			const auto button = box->addRow(object_ptr<Ui::SettingsButton>(box,
				TrValue(u"Enabled"_q, u"Включено"_q), st::settingsPluginSettingRow),
				style::margins());
			const auto &padding = st::settingsPluginSettingRow.padding;
			button->setPaddingOverride(style::margins(
				st::boxRowPadding.left(), padding.top(),
				st::boxRowPadding.right(), padding.bottom()));
			button->toggleOn(value(feature));
			button->toggledChanges() | rpl::on_next([=](bool enabled) {
				set(feature, enabled);
			}, button->lifetime());
			box->addButton(TrValue(u"Done"_q, u"Готово"_q), [=] { box->closeBox(); });
		});
	};
	const auto add = [=](not_null<Ui::VerticalLayout*> layout, ExtraFeature feature, QString en, QString ru) {
		layout->add(object_ptr<SplitToggleRow>(
			layout, TrValue(en, ru), rpl::single(QString()), value(feature),
			[=] { details(feature, en, ru); },
			[=](bool enabled) { set(feature, enabled); },
			Tr(u"Toggle %1", u"Переключить %1").arg(Tr(en, ru))));
	};
	switch (page) {
	case FeaturePage::Appearance: {
		add(layout, ExtraFeature::ShowSettingsCategories,
			u"Show settings categories"_q, u"Отображать категории настроек"_q);
		add(layout, ExtraFeature::TimestampSeconds,
			u"Show seconds in timestamps"_q,
			u"Показывать секунды в метках времени"_q);
		add(layout, ExtraFeature::Mutual, u"Show mutual contacts"_q, u"Отмечать взаимные контакты"_q);
		add(layout, ExtraFeature::HidePaid, u"Hide paid reactions"_q, u"Скрыть платные реакции"_q);
		add(layout, ExtraFeature::PollResults, u"Poll results before voting"_q,
			u"Результаты опросов до голосования"_q);
		add(layout, ExtraFeature::ShowBandwidth, u"Show call bandwidth"_q, u"Скорость соединения в звонке"_q);
	} break;
	case FeaturePage::Chats: {
		const auto subsection = [&](QString en, QString ru, bool first = false) {
			if (!categorized) {
				return;
			}
			if (!first) {
				Ui::AddSkip(layout);
				Ui::AddDivider(layout);
			}
			Ui::AddSkip(layout);
			const auto inset = st::settingsPluginSettingRow.padding.left()
				- st::defaultSubsectionTitlePadding.left();
			Ui::AddSubsectionTitle(layout, TrValue(en, ru), style::margins(inset, 0, 0, 0));
		};
		subsection(u"General"_q, u"Общие"_q, true);
		add(layout, ExtraFeature::FastPreview, u"Open previews faster"_q, u"Быстрый предпросмотр чата"_q);
		add(layout, ExtraFeature::LocalDrafts, u"Keep local drafts"_q, u"Сохранять местные черновики"_q);

		subsection(u"Sending"_q, u"Отправка"_q);
		add(layout, ExtraFeature::ForwardFromAccount,
			u"Forward from another account"_q, u"Пересылка с другого аккаунта"_q);
		add(layout, ExtraFeature::NoPreview, u"Disable automatic link previews"_q, u"Без предпросмотра ссылок"_q);

		subsection(u"Messages and polls"_q, u"Сообщения и опросы"_q);
		const auto optionsProducer = [=] {
			return forwardedDateOptions
				? forwardedDateOptions()
				: rpl::single(ForwardedDateOptions{});
		};
		layout->add(object_ptr<SplitToggleRow>(
			layout,
			TrValue(
				u"Original date on forwarded messages"_q,
				u"Дата пересланного сообщения"_q),
			optionsProducer() | rpl::map([](ForwardedDateOptions options) {
				return ForwardedStyleName(options.style);
			}),
			value(ExtraFeature::ForwardedOriginalDate),
			[=] {
				open([=](not_null<Ui::GenericBox*> box) {
					BuildForwardedDateSettingsBox(
						box,
						optionsProducer(),
						setForwardedDateOptions,
						value(ExtraFeature::TimestampSeconds));
				});
			},
			[=](bool enabled) {
				set(ExtraFeature::ForwardedOriginalDate, enabled);
			},
			Tr(u"Toggle original date on forwarded messages",
				u"Переключить дату пересланного сообщения")));
		add(layout, ExtraFeature::ConfirmVotes,
			u"Confirm votes in polls"_q, u"Подтверждать голос в опросах"_q);

		subsection(u"Voice and video notes"_q, u"Голосовые и кружки"_q);
		add(layout, ExtraFeature::ReviewRecording, u"Review voice and video notes"_q, u"Проверять голосовые и кружки"_q);
		add(layout, ExtraFeature::PauseRound, u"Pause video notes after seeking"_q, u"Пауза после перемотки кружка"_q);

		subsection(u"File transfers"_q, u"Передача файлов"_q);
		add(layout, ExtraFeature::FastDownload, u"Accelerate downloads"_q, u"Ускорять скачивание"_q);
		add(layout, ExtraFeature::FastUpload, u"Accelerate uploads"_q, u"Ускорять отправку"_q);
	} break;
	case FeaturePage::Keywords: fillKeywords(); break;
	case FeaturePage::Privacy: {
		if (captureSupported) {
			add(layout, ExtraFeature::HideFromCapture,
				u"Hide window from capture"_q, u"Скрывать окно от захвата"_q);
		} else {
			layout->add(object_ptr<Ui::FlatLabel>(layout, TrValue(
				u"Window capture protection is unavailable on this platform."_q,
				u"Защита окна от захвата недоступна на этой платформе."_q),
				st::boxLabel), st::settingsPluginTextMargin);
		}
		add(layout, ExtraFeature::LinkDestinations,
			u"Show destinations of suspicious links"_q,
			u"Показывать адрес подозрительных ссылок"_q);
		const auto protectedMedia = ExtraFeature::SaveProtectedMedia;
		const auto enabled = std::make_shared<rpl::variable<bool>>(value(protectedMedia));
		const auto manage = [=] {
			if (enabled->current()) {
				details(protectedMedia, u"Copy and forward content"_q, u"Копирование и пересылка контента"_q);
				return;
			}
			open([=](not_null<Ui::GenericBox*> box) {
				box->setTitle(TrValue(u"Copy and forward content"_q,
					u"Копирование и пересылка контента"_q));
				box->addRow(object_ptr<Ui::FlatLabel>(box, TrValue(
					u"Enable this only when the channel or chat owner has allowed you to copy, save and forward its content. You are responsible for how you use this content."_q,
					u"Включайте эту функцию только если владелец канала или чата разрешил вам копировать, сохранять и пересылать материалы. Вы сами несёте ответственность за использование этих материалов."_q),
					st::boxLabel));
				const auto understood = box->addRow(object_ptr<Ui::Checkbox>(box,
					Tr(u"I understand and acknowledge this"_q,
						u"Я понимаю и осознаю"_q), false,
					st::defaultBoxCheckbox));
				const auto enable = box->addButton(TrValue(u"Enable"_q, u"Включить"_q), [=] {
					if (understood->checked()) {
						set(protectedMedia, true);
						box->closeBox();
					}
				}, st::settingsPluginDialog);
				enable->setDisabled(true);
				understood->checkedValue() | rpl::on_next([=](bool checked) {
					enable->setDisabled(!checked);
					enable->setTextFgOverride(checked
						? std::nullopt
						: std::make_optional(st::windowSubTextFg->c));
				}, enable->lifetime());
				box->addButton(TrValue(u"Cancel"_q, u"Отмена"_q), [=] {
					box->closeBox();
				});
			});
		};
		layout->add(object_ptr<SplitToggleRow>(layout,
			TrValue(u"Copy and forward content"_q, u"Копирование и пересылка контента"_q),
			rpl::single(QString()), enabled->value(), manage,
			[=](bool checked) {
				if (checked) {
					manage();
				} else {
					set(protectedMedia, false);
				}
			}, Tr(u"Toggle copying and forwarding", u"Переключить копирование и пересылку")));
	} break;
	}
}

void AddHistoryStartAction(not_null<Ui::PopupMenu*> menu, Fn<void()> click) {
	menu->addAction(Tr(u"Go to beginning", u"В начало чата"),
		std::move(click), &st::ovygramMenuIconHistoryStart);
}

QString FormatInlinePollVotes(int percent, const QString &votes) {
	return QString::number(percent) + u"% · "_q + votes;
}

} // namespace Ovygram
