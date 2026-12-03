#include "ovygram/details_view.h"

#include "info/profile/info_profile_text.h"
#include "ovygram/i18n_rpl.h"
#include "ovygram/plugin_popup_menu.h"
#include "ovygram/profile_registration_anchors.h"
#include "ui/layers/generic_box.h"
#include "ui/text/text_variant.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/popup_menu.h"
#include "ui/wrap/slide_wrap.h"
#include "ui/wrap/table_layout.h"
#include "styles/style_boxes.h"
#include "styles/style_info_profile_actions.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_plugin_management.h"

#include <QtCore/QLocale>
#include <QtCore/QStringList>
#include <QtGui/QClipboard>
#include <QtGui/QGuiApplication>

#include <algorithm>

namespace Ovygram {
namespace {

[[nodiscard]] rpl::producer<QString> ProfileIdLabel(ProfilePeerKind kind) {
	switch (kind) {
	case ProfilePeerKind::User:
		return TrValue(u"User ID"_q, u"ID пользователя"_q);
	case ProfilePeerKind::Group:
		return TrValue(u"Group ID"_q, u"ID группы"_q);
	case ProfilePeerKind::Channel:
		return TrValue(u"Channel ID"_q, u"ID канала"_q);
	}
	Unexpected("Profile peer kind.");
}

Info::Profile::TextWithLabel MakeProfileRow(
		QWidget *parent,
		rpl::producer<QString> value,
		rpl::producer<QString> caption) {
	return Info::Profile::CreateTextWithLabel(
		parent,
		v::text::take_marked(std::move(caption)),
		v::text::take_marked(std::move(value)),
		st::infoLabel,
		st::infoLabeledOneLine,
		st::infoProfileLabeledPadding);
}

struct RegistrationEstimate {
	enum class Bound { None, Earlier, Later };
	qint64 timestamp = 0;
	Bound bound = Bound::None;
};

RegistrationEstimate EstimateRegistration(quint64 userId) {
	if (!userId) {
		return {};
	}
	using Registration::kAnchors;
	using Bound = RegistrationEstimate::Bound;
	const auto right = std::ranges::lower_bound(kAnchors, userId, {}, &Registration::Anchor::id);
	if (right == std::end(kAnchors)) {
		return { (right - 1)->timestamp, Bound::Later };
	} else if (right->id == userId) {
		return { right->timestamp };
	} else if (right == std::begin(kAnchors)) {
		return { right->timestamp, Bound::Earlier };
	}
	const auto &left = *(right - 1);
	const auto fraction = (userId - left.id) / double(right->id - left.id);
	return { qint64(left.timestamp + (right->timestamp - left.timestamp) * fraction) };
}

} // namespace

rpl::producer<QString> ProfileRegistrationValue(
		quint64 userId,
		rpl::producer<QDate> telegramMonth) {
	const auto estimate = EstimateRegistration(userId);
	return rpl::combine(
		std::move(telegramMonth),
		I18n::LanguageValue()
	) | rpl::map([=](QDate date, const QString &) {
		using Bound = RegistrationEstimate::Bound;
		auto bound = Bound::None;
		if (!date.isValid()) {
			if (!estimate.timestamp) {
				return Tr(u"Unavailable", u"Нет данных");
			}
			date = QDate(1970, 1, 1).addDays(estimate.timestamp / 86'400);
			bound = estimate.bound;
		}
		const auto locale = QLocale(I18n::IsRussian() ? QLocale::Russian : QLocale::English);
		const auto month = locale.standaloneMonthName(date.month()) + u' ' + QString::number(date.year());
		if (bound == Bound::Earlier) {
			return Tr(u"%1 or earlier", u"%1 или раньше").arg(month);
		} else if (bound == Bound::Later) {
			return Tr(u"%1 or later", u"%1 или позже").arg(month);
		}
		return month;
	}) | rpl::distinct_until_changed();
}

std::vector<object_ptr<Ui::SlideWrap<Ui::VerticalLayout>>> MakeProfileInfo(
		QWidget *parent,
		ProfilePeerKind kind,
		QString id,
		rpl::producer<QString> registration) {
	auto result = std::vector<object_ptr<Ui::SlideWrap<Ui::VerticalLayout>>>();
	if (!id.isEmpty()) {
		auto row = MakeProfileRow(
			parent,
			rpl::single(std::move(id)),
			ProfileIdLabel(kind));
		TrValue(u"Copy ID"_q, u"Скопировать ID"_q) | rpl::on_next([label = row.text](
				const QString &text) {
			label->setContextCopyText(text);
		}, row.text->lifetime());
		result.push_back(std::move(row.wrap));
	}
	if (registration) {
		auto row = MakeProfileRow(
			parent,
			std::move(registration),
			TrValue(
				u"Approximate registration date"_q,
				u"Примерная дата регистрации"_q));
		result.push_back(std::move(row.wrap));
	}
	return result;
}

void AddMessageInfoMenuItem(
		not_null<Ui::PopupMenu*> menu,
		Fn<void()> activate) {
	AddNamedPopupMenuAction(
		menu,
		u"message_info"_q,
		Tr(u"Information", u"Информация"),
		std::move(activate),
		&st::menuIconInfo);
}

void BuildMessageInfoBox(not_null<Ui::GenericBox*> box, MessageInfo info) {
	box->setTitle(TrValue(u"Message information"_q, u"Информация о сообщении"_q));
	box->setWidth(st::boxWideWidth);
	const auto table = box->addRow(object_ptr<Ui::TableLayout>(box));
	auto clipboard = QStringList();
	for (const auto &[caption, value] : info.rows) {
		auto label = object_ptr<Ui::FlatLabel>(table, value, st::ovygramMessageInfoValue);
		if (info.allowCopy) {
			label->setSelectable(true);
			label->setContextCopyText(Tr(u"Copy value", u"Скопировать значение"));
			clipboard.push_back(caption + u": "_q + value);
		}
		table->addRow(
			object_ptr<Ui::FlatLabel>(table, caption, st::ovygramMessageInfoCaption),
			std::move(label),
			st::ovygramMessageInfoCellPadding,
			st::ovygramMessageInfoCellPadding);
	}
	if (!info.text.isEmpty()) {
		box->addSkip(st::boxLittleSkip);
		const auto caption = Tr(u"Message text", u"Текст сообщения");
		box->addRow(object_ptr<Ui::FlatLabel>(box, caption, st::defaultSubTextLabel));
		const auto label = box->addRow(object_ptr<Ui::FlatLabel>(
			box, info.text, st::boxLabel));
		label->setSelectable(info.allowCopy);
		label->setBreakEverywhere(true);
		if (info.allowCopy) {
			clipboard.push_back(u"\n"_q + caption + u"\n"_q + info.text);
		}
	}
	box->addSkip(st::boxLittleSkip);
	if (info.allowCopy) {
		box->addButton(TrValue(u"Copy details"_q, u"Скопировать сведения"_q),
			[text = clipboard.join(u'\n')] {
				QGuiApplication::clipboard()->setText(text);
			});
	}
	box->addButton(TrValue(u"Close"_q, u"Закрыть"_q), [=] { box->closeBox(); });
}

} // namespace Ovygram
