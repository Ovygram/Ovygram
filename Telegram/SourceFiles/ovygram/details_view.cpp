#include "ovygram/details_view.h"

#include "ovygram/i18n_rpl.h"
#include "ovygram/plugin_popup_menu.h"
#include "ui/layers/generic_box.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/popup_menu.h"
#include "ui/wrap/slide_wrap.h"
#include "ui/wrap/table_layout.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_plugin_management.h"

#include <QtCore/QLocale>
#include <QtCore/QStringList>
#include <QtGui/QClipboard>
#include <QtGui/QGuiApplication>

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

Ui::FlatLabel *AddProfileRow(
		not_null<Ui::VerticalLayout*> layout,
		rpl::producer<QString> value,
		rpl::producer<QString> caption) {
	auto content = object_ptr<Ui::VerticalLayout>(layout);
	const auto row = content.data();
	const auto label = row->add(object_ptr<Ui::FlatLabel>(
		row,
		std::move(value),
		st::defaultFlatLabel));
	label->setSelectable(true);
	row->add(object_ptr<Ui::FlatLabel>(
		row,
		std::move(caption),
		st::defaultSubTextLabel));
	layout->add(std::move(content), st::ovygramProfileInfoPadding);
	return label;
}

} // namespace

object_ptr<Ui::SlideWrap<Ui::VerticalLayout>> MakeProfileInfo(
		QWidget *parent,
		ProfilePeerKind kind,
		QString id,
		rpl::producer<QDate> registration) {
	auto result = object_ptr<Ui::SlideWrap<Ui::VerticalLayout>>(
		parent,
		object_ptr<Ui::VerticalLayout>(parent));
	const auto layout = result->entity();
	if (!id.isEmpty()) {
		const auto label = AddProfileRow(
			layout,
			rpl::single(std::move(id)),
			ProfileIdLabel(kind));
		TrValue(u"Copy ID"_q, u"Скопировать ID"_q) | rpl::on_next([=](
				const QString &text) {
			label->setContextCopyText(text);
		}, label->lifetime());
	}
	if (registration) {
		AddProfileRow(
			layout,
			rpl::combine(
				std::move(registration),
				I18n::LanguageValue()
			) | rpl::map([](const QDate &date, const QString &) {
				if (!date.isValid()) {
					return Tr(u"Unavailable", u"Нет данных");
				}
				const auto locale = QLocale(I18n::IsRussian()
					? QLocale::Russian
					: QLocale::English);
				return locale.standaloneMonthName(date.month())
					+ u' ' + QString::number(date.year());
			}),
			TrValue(
				u"Approximate registration date"_q,
				u"Примерная дата регистрации"_q));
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
