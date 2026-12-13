#pragma once

#include "ovygram/keyword_match.h"
#include "ovygram/i18n_rpl.h"
#include "styles/style_boxes.h"
#include "styles/style_widgets.h"
#include "ui/layers/generic_box.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"

namespace Ovygram::Keywords {

inline void Editor(not_null<Ui::GenericBox*> box, QJsonObject rule,
		Fn<void(QJsonObject)> save, Fn<void()> remove) {
	box->setWidth(style::ConvertScale(420));
	box->setTitle(TrValue(u"Keyword alert"_q, u"Уведомление по словам"_q));
	const auto field = [&](QString en, QString ru, QString key) {
		const auto result = box->addRow(object_ptr<Ui::InputField>(box,
			st::defaultInputField, Ui::InputField::Mode::NoNewlines,
			TrValue(en, ru), rule.value(key).toString()));
		result->setMaxLength(256);
		return result;
	};
	const auto pattern = field(u"Word, phrase or regex"_q, u"Слово, фраза или выражение"_q, u"pattern"_q);
	const auto exclude = field(u"Ignore if text contains…"_q, u"Исключить, если есть…"_q, u"exclude"_q);
	const auto section = [&](QString en, QString ru) {
		box->addSkip(style::ConvertScale(16));
		box->addRow(object_ptr<Ui::FlatLabel>(box, TrValue(en, ru), st::boxLabel));
		box->addSkip(style::ConvertScale(6));
	};
	section(u"Matching"_q, u"Условия совпадения"_q);
	const auto check = [&](QString text, QString key, bool fallback = false) {
		box->addSkip(style::ConvertScale(5));
		return box->addRow(object_ptr<Ui::Checkbox>(box, text,
			rule.value(key).toBool(fallback), st::defaultBoxCheckbox));
	};
	const auto enabled = check(Tr(u"Enabled", u"Включено"), u"enabled"_q, true);
	const auto regex = check(Tr(u"Regular expression", u"Регулярное выражение"), u"regex"_q);
	const auto similar = check(Tr(u"Similar forms (Russian)", u"Похожие формы слов"), u"similar"_q);
	const auto whole = check(Tr(u"Whole words", u"Слова целиком"), u"whole"_q, true);
	const auto sensitive = check(Tr(u"Match case", u"Учитывать регистр"), u"case"_q);
	regex->checkedValue() | rpl::on_next([=](bool checked) {
		similar->setDisabled(checked);
		whole->setDisabled(checked);
	}, box->lifetime());
	section(u"Delivery"_q, u"Способ доставки"_q);
	const auto destination = std::make_shared<Ui::RadiobuttonGroup>(rule.value("mode").toInt());
	auto index = 0;
	for (const auto &label : {
			Tr(u"Normal notification", u"Обычное уведомление"),
			Tr(u"Saved Messages", u"В Избранное"),
			(rule.value("recipient").toString().isEmpty()
				? Tr(u"Choose a chat…", u"Выбрать чат…")
				: Tr(u"Chat: %1", u"Чат: %1").arg(rule.value("recipient").toString())) }) {
		box->addSkip(style::ConvertScale(5));
		box->addRow(object_ptr<Ui::Radiobutton>(
			box, destination, index++, label, st::defaultBoxCheckbox));
	}
	box->addSkip(style::ConvertScale(12));
	box->addRow(object_ptr<Ui::FlatLabel>(box, TrValue(
		u"Chat alerts send the source name and a message reference. Other recipients may see them."_q,
		u"В чат отправятся название источника и ссылка или номер сообщения. Их увидят получатели."_q),
		st::boxLabel));
	box->addButton(TrValue(u"Save"_q, u"Сохранить"_q), [=] {
		auto updated = rule;
		updated.insert("pattern", pattern->getLastText().trimmed());
		updated.insert("exclude", exclude->getLastText().trimmed());
		updated.insert("enabled", enabled->checked());
		updated.insert("regex", regex->checked());
		updated.insert("similar", similar->checked() && !regex->checked());
		updated.insert("whole", whole->checked() && !regex->checked());
		updated.insert("case", sensitive->checked());
		updated.insert("mode", destination->current());
		const auto text = updated.value("pattern").toString();
		if (text.isEmpty() || !Expression(updated).isValid()
				|| (updated.value("similar").toBool() && Phrase(text, false).isEmpty())) {
			pattern->showError();
			box->showToast(Tr(u"Check the pattern", u"Проверьте выражение"));
			return;
		}
		box->closeBox();
		save(updated);
	});
	if (remove) {
		box->addButton(TrValue(u"Delete"_q, u"Удалить"_q), [=] {
			box->closeBox();
			remove();
		});
	}
	box->addButton(TrValue(u"Cancel"_q, u"Отмена"_q), [=] { box->closeBox(); });
}

} // namespace Ovygram::Keywords
