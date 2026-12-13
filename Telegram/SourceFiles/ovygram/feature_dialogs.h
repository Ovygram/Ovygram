#pragma once

#include "ovygram/i18n_rpl.h"
#include "styles/style_boxes.h"
#include "styles/style_widgets.h"
#include "ui/layers/generic_box.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"

namespace Ovygram {

inline void AuthorSearchBox(not_null<Ui::GenericBox*> box, Fn<void(QString)> find) {
	box->setTitle(TrValue(u"Find messages by author"_q, u"Поиск сообщений автора"_q));
	const auto field = box->addRow(object_ptr<Ui::InputField>(box,
		st::defaultInputField, Ui::InputField::Mode::NoNewlines,
		TrValue(u"@username"_q, u"@имя пользователя"_q)));
	box->setFocusCallback([=] { field->setFocusFast(); });
	const auto submit = [=] {
		auto name = field->getLastText().trimmed();
		if (name.startsWith(QChar(u'@'))) {
			name.remove(0, 1);
		}
		if (!name.isEmpty()) {
			box->closeBox();
			find(name);
		}
	};
	box->addButton(TrValue(u"Search"_q, u"Искать"_q), submit);
	field->submits() | rpl::on_next(submit, field->lifetime());
}

inline void DeviceBox(not_null<Ui::GenericBox*> box, QString device, QString system,
		QString defaultDevice, QString defaultSystem, Fn<void(QString, QString)> save) {
	box->setTitle(TrValue(u"This device"_q, u"Это устройство"_q));
	const auto input = [&](QString en, QString ru, QString current, QString fallback, int limit) {
		box->addRow(object_ptr<Ui::FlatLabel>(box, TrValue(en, ru), st::boxLabel));
		const auto field = box->addRow(object_ptr<Ui::InputField>(box, st::defaultInputField,
			Ui::InputField::Mode::NoNewlines, rpl::single(fallback), current));
		field->setMaxLength(limit);
		return field;
	};
	const auto name = input(u"Device model"_q, u"Модель устройства"_q, device, defaultDevice, 32);
	const auto os = input(u"OS version"_q, u"Версия ОС"_q, system, defaultSystem, 48);
	box->addRow(object_ptr<Ui::FlatLabel>(box, TrValue(
		u"Applies to all accounts after restart. Clear a field to restore its default."_q,
		u"После перезапуска изменения коснутся всех аккаунтов. Очистите поле, чтобы вернуть исходное значение."_q),
		st::boxLabel));
	box->setFocusCallback([=] { name->setFocusFast(); });
	const auto submit = [=] {
		save(name->getLastText(), os->getLastText());
		box->closeBox();
	};
	name->submits() | rpl::on_next(submit, name->lifetime());
	os->submits() | rpl::on_next(submit, os->lifetime());
	box->addButton(TrValue(u"Save"_q, u"Сохранить"_q), submit);
	box->addButton(TrValue(u"Cancel"_q, u"Отмена"_q), [=] { box->closeBox(); });
}

} // namespace Ovygram
