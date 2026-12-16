#pragma once

#include "ovygram/keyword_match.h"
#include "ovygram/i18n_rpl.h"
#include "styles/palette.h"
#include "styles/style_boxes.h"
#include "styles/style_plugin_management.h"
#include "styles/style_widgets.h"
#include "ui/abstract_button.h"
#include "ui/layers/generic_box.h"
#include "ui/painter.h"
#include "ui/rp_widget.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/padding_wrap.h"
#include "ui/wrap/slide_wrap.h"
#include "ui/wrap/vertical_layout.h"

#include <QtCore/QJsonArray>
#include <QtCore/QPointer>
#include <QtGui/QPainterPath>
#include <QtGui/QPen>

#include <algorithm>
#include <array>
#include <vector>

namespace Ovygram::Keywords {

using ChatPicker = Fn<void(
	int scope,
	QJsonArray selected,
	Fn<void(QJsonArray)> done)>;

namespace details {

class RemoveChip final : public Ui::AbstractButton {
public:
	RemoveChip(QWidget *parent, QString accessible, Fn<void()> onClick)
	: Ui::AbstractButton(parent) {
		setAccessibleName(std::move(accessible));
		setClickedCallback(std::move(onClick));
		const auto side = style::ConvertScale(26);
		resize(side, side);
	}

protected:
	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		auto hq = PainterHighQualityEnabler(p);
		if (isOver()) {
			p.setPen(Qt::NoPen);
			p.setBrush(st::windowBgOver);
			p.drawEllipse(rect());
		}
		auto pen = QPen(isOver() ? st::windowFg->c : st::windowSubTextFg->c,
			style::ConvertFloatScale(1.6));
		pen.setCapStyle(Qt::RoundCap);
		p.setPen(pen);
		const auto m = style::ConvertScale(8);
		p.drawLine(m, m, width() - m, height() - m);
		p.drawLine(width() - m, m, m, height() - m);
	}
};

class PatternRow final : public Ui::RpWidget {
public:
	PatternRow(
		QWidget *parent,
		rpl::producer<QString> placeholder,
		const QString &value,
		bool removable,
		Fn<void()> onChanged,
		Fn<void()> onRemove)
	: Ui::RpWidget(parent)
	, _field(this, st::defaultInputField, Ui::InputField::Mode::MultiLine,
		std::move(placeholder), value)
	, _remove(removable
		? object_ptr<RemoveChip>(this, Tr(u"Remove word", u"Удалить вариант"), std::move(onRemove))
		: object_ptr<RemoveChip>(nullptr)) {
		_field->setMaxLength(256);
		_field->changes() | rpl::on_next(std::move(onChanged), lifetime());
		_field->heightChanges() | rpl::on_next([=, this] {
			if (width() > 0) {
				resizeToWidth(width());
			}
		}, lifetime());
	}

	[[nodiscard]] not_null<Ui::InputField*> field() const {
		return _field.data();
	}

	void setRemovable(bool removable, Fn<void()> onRemove = nullptr) {
		if (removable && !_remove) {
			_remove.create(this, Tr(u"Remove word", u"Удалить вариант"), std::move(onRemove));
			_remove->show();
		} else if (!removable && _remove) {
			_remove.destroy();
		}
		if (width() > 0) {
			resizeToWidth(width());
		}
	}

protected:
	int resizeGetHeight(int newWidth) override {
		const auto gap = style::ConvertScale(6);
		const auto removeW = _remove ? (_remove->width() + gap) : 0;
		const auto fieldW = std::max(style::ConvertScale(80), newWidth - removeW);
		_field->resizeToWidth(fieldW);
		_field->moveToLeft(0, 0, newWidth);
		const auto h = _field->height();
		if (_remove) {
			const auto top = std::max(0, h - _remove->height() - style::ConvertScale(6));
			_remove->moveToRight(0, top, newWidth);
		}
		return h;
	}

private:
	object_ptr<Ui::InputField> _field;
	object_ptr<RemoveChip> _remove;
};

class TokenChip final : public Ui::AbstractButton {
public:
	TokenChip(QWidget *parent, QString text, Fn<void()> onClick)
	: Ui::AbstractButton(parent)
	, _text(std::move(text)) {
		setAccessibleName(_text);
		setClickedCallback(std::move(onClick));
		const auto font = st::normalFont;
		const auto hPad = style::ConvertScale(9);
		const auto vPad = style::ConvertScale(4);
		resize(font->width(_text) + 2 * hPad, font->height + 2 * vPad);
	}

protected:
	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		auto hq = PainterHighQualityEnabler(p);
		const auto radius = height() / 2.0;
		auto bg = isOver() ? st::windowBgRipple->c : st::windowBgOver->c;
		p.setPen(Qt::NoPen);
		p.setBrush(bg);
		p.drawRoundedRect(rect(), radius, radius);
		p.setFont(st::normalFont);
		p.setPen(st::lightButtonFg->c);
		p.drawText(rect(), Qt::AlignCenter, _text);
	}

private:
	QString _text;
};

class WrapRow final : public Ui::RpWidget {
public:
	explicit WrapRow(QWidget *parent, int gapX = 6, int gapY = 6)
	: Ui::RpWidget(parent)
	, _gapX(style::ConvertScale(gapX))
	, _gapY(style::ConvertScale(gapY)) {
	}

	template <typename Widget, typename... Args>
	not_null<Widget*> add(Args &&...args) {
		const auto child = Ui::CreateChild<Widget>(this, std::forward<Args>(args)...);
		child->show();
		_items.push_back(child);
		return child;
	}

protected:
	int resizeGetHeight(int newWidth) override {
		auto x = 0;
		auto y = 0;
		auto rowHeight = 0;
		for (const auto &item : _items) {
			if (!item || item->isHidden()) {
				continue;
			}
			const auto w = item->width();
			const auto h = item->height();
			if (x > 0 && x + w > newWidth) {
				x = 0;
				y += rowHeight + _gapY;
				rowHeight = 0;
			}
			item->moveToLeft(x, y, newWidth);
			x += w + _gapX;
			rowHeight = std::max(rowHeight, h);
		}
		return y + rowHeight;
	}

private:
	int _gapX = 0;
	int _gapY = 0;
	std::vector<QPointer<Ui::RpWidget>> _items;
};

class PreviewCard final : public Ui::RpWidget {
public:
	PreviewCard(QWidget *parent, rpl::producer<QString> title, rpl::producer<QString> body)
	: Ui::RpWidget(parent)
	, _title(this, std::move(title), st::ovygramMessageInfoCaption)
	, _body(this, std::move(body), st::ovygramMessageInfoValue) {
		_title->setSelectable(false);
		_body->setSelectable(true);
		_body->heightValue() | rpl::on_next([=, this] {
			if (width() > 0) {
				resizeToWidth(width());
			}
		}, lifetime());
	}

protected:
	int resizeGetHeight(int newWidth) override {
		const auto hPad = style::ConvertScale(12);
		const auto vPad = style::ConvertScale(9);
		const auto gap = style::ConvertScale(4);
		const auto inner = std::max(style::ConvertScale(60), newWidth - 2 * hPad);
		_title->resizeToWidth(inner);
		_title->moveToLeft(hPad, vPad, newWidth);
		_body->resizeToWidth(inner);
		_body->moveToLeft(hPad, vPad + _title->height() + gap, newWidth);
		return vPad + _title->height() + gap + _body->height() + vPad;
	}

	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		auto hq = PainterHighQualityEnabler(p);
		const auto radius = style::ConvertScale(10);
		p.setBrush(st::windowBgOver);
		auto border = st::windowSubTextFg->c;
		border.setAlphaF(0.16);
		p.setPen(QPen(border, st::lineWidth));
		p.drawRoundedRect(rect().adjusted(0, 0, -1, -1), radius, radius);
	}

private:
	object_ptr<Ui::FlatLabel> _title;
	object_ptr<Ui::FlatLabel> _body;
};

inline QString SelectedChatsText(const QJsonArray &chats) {
	if (chats.isEmpty()) {
		return Tr(u"No chats selected yet"_q, u"Чаты пока не выбраны"_q);
	}
	auto names = QStringList();
	names.reserve(chats.size());
	for (const auto &entry : chats) {
		const auto name = entry.toObject().value("name").toString().trimmed();
		names.push_back(name.isEmpty() ? entry.toObject().value("id").toString() : name);
	}
	if (names.size() <= 4) {
		return Tr(u"Selected (%1): %2"_q, u"Выбрано (%1): %2"_q)
			.arg(names.size())
			.arg(names.join(u", "_q));
	}
	return Tr(u"Selected (%1): %2 and %3 more"_q, u"Выбрано (%1): %2 и ещё %3"_q)
		.arg(names.size())
		.arg(names.mid(0, 3).join(u", "_q))
		.arg(names.size() - 3);
}

} // namespace details

inline void Editor(not_null<Ui::GenericBox*> box, QJsonObject rule,
		Fn<void(QJsonObject)> save, Fn<void()> remove,
		ChatPicker pickChats = nullptr) {
	box->setWidth(style::ConvertScale(440));
	box->setTitle(TrValue(u"Keyword alert"_q, u"Уведомление по словам"_q));

	const auto patternsWrap = box->addRow(object_ptr<Ui::VerticalLayout>(box));
	const auto patternRows = box->lifetime().make_state<std::vector<QPointer<details::PatternRow>>>();
	const auto onPatternChanged = box->lifetime().make_state<Fn<void()>>([] {});
	const auto addPatternBtn = box->addRow(
		object_ptr<Ui::LinkButton>(
			box,
			Tr(u"+ Add alternative (OR)"_q, u"+ Добавить вариант (ИЛИ)"_q),
			st::boxLinkButton),
		style::margins(st::boxRowPadding.left(), style::ConvertScale(6), st::boxRowPadding.right(), 0));

	const auto pruneRows = [=] {
		patternRows->erase(
			std::remove_if(patternRows->begin(), patternRows->end(), [](const auto &row) {
				return !row;
			}),
			patternRows->end());
		addPatternBtn->setVisible(int(patternRows->size()) < MaxPatternsPerRule);
	};

	const auto addPatternRow = [=](const QString &initial, bool focus) {
		pruneRows();
		if (int(patternRows->size()) >= MaxPatternsPerRule) {
			return;
		}
		const auto isExtra = !patternRows->empty();
		const auto placeholder = isExtra
			? TrValue(u"Or word, phrase or regex"_q, u"Или слово, фраза или выражение"_q)
			: TrValue(u"Word, phrase or regex"_q, u"Слово, фраза или выражение"_q);
		auto holder = std::make_shared<QPointer<details::PatternRow>>();
		const auto row = patternsWrap->add(
			object_ptr<details::PatternRow>(
				patternsWrap,
				placeholder,
				initial,
				isExtra,
				[=] { (*onPatternChanged)(); },
				[=] {
					if (const auto target = holder->data()) {
						delete target;
						pruneRows();
						(*onPatternChanged)();
					}
				}),
			isExtra ? style::margins(0, style::ConvertScale(4), 0, 0) : style::margins());
		*holder = row;
		patternRows->push_back(row);
		pruneRows();
		if (focus) {
			row->field()->setFocusFast();
		}
	};

	const auto initialPatterns = Patterns(rule);
	if (initialPatterns.isEmpty()) {
		addPatternRow(QString(), false);
	} else {
		for (const auto &entry : initialPatterns) {
			addPatternRow(entry, false);
		}
	}
	addPatternBtn->addClickHandler([=] {
		addPatternRow(QString(), true);
	});

	box->addSkip(style::ConvertScale(4));
	const auto exclude = box->addRow(object_ptr<Ui::InputField>(box,
		st::defaultInputField, Ui::InputField::Mode::MultiLine,
		TrValue(u"Ignore if text contains…"_q, u"Исключить, если есть…"_q),
		rule.value("exclude").toString()));
	exclude->setMaxLength(256);

	const auto section = [&](QString en, QString ru) {
		box->addSkip(style::ConvertScale(16));
		box->addRow(object_ptr<Ui::FlatLabel>(box, TrValue(en, ru), st::settingsPluginSectionTitle));
		box->addSkip(style::ConvertScale(4));
	};

	section(u"Matching"_q, u"Условия совпадения"_q);
	const auto check = [&](QString text, QString key, bool fallback = false) {
		box->addSkip(style::ConvertScale(5));
		return box->addRow(object_ptr<Ui::Checkbox>(box, text,
			rule.value(key).toBool(fallback), st::defaultBoxCheckbox));
	};
	const auto enabled = check(Tr(u"Enabled", u"Включено"), u"enabled"_q, true);
	const auto regex = check(Tr(u"Regular expression", u"Регулярное выражение"), u"regex"_q);
	const auto similar = check(Tr(u"Similar word forms", u"Похожие формы слов"), u"similar"_q);
	const auto whole = check(Tr(u"Whole words", u"Слова целиком"), u"whole"_q, true);
	const auto sensitive = check(Tr(u"Match case", u"Учитывать регистр"), u"case"_q);
	regex->checkedValue() | rpl::on_next([=](bool checked) {
		similar->setDisabled(checked);
		whole->setDisabled(checked);
	}, box->lifetime());

	section(u"Chats"_q, u"Чаты"_q);
	const auto initialScope = std::clamp(rule.value("chatScope").toInt(0), 0, 2);
	const auto chatScope = std::make_shared<Ui::RadiobuttonGroup>(initialScope);
	const auto selectedChats = box->lifetime().make_state<rpl::variable<QJsonArray>>(
		rule.value("chats").toArray());
	auto scopeIndex = 0;
	for (const auto &label : {
			Tr(u"All chats", u"Все чаты"),
			Tr(u"Only selected chats", u"Только выбранные чаты"),
			Tr(u"Except selected chats", u"Кроме выбранных чатов") }) {
		box->addSkip(style::ConvertScale(5));
		box->addRow(object_ptr<Ui::Radiobutton>(
			box, chatScope, scopeIndex++, label, st::defaultBoxCheckbox));
	}

	const auto chatsWrap = box->addRow(
		object_ptr<Ui::SlideWrap<Ui::VerticalLayout>>(
			box,
			object_ptr<Ui::VerticalLayout>(box)));
	const auto chatsInner = chatsWrap->entity();
	chatsInner->add(
		object_ptr<Ui::FixedHeightWidget>(chatsInner, style::ConvertScale(6)));
	const auto chatsActions = chatsInner->add(object_ptr<details::WrapRow>(chatsInner, 14, 4));
	const auto chooseChatsBtn = chatsActions->add<Ui::LinkButton>(
		Tr(u"Choose chats…", u"Выбрать чаты…"),
		st::boxLinkButton);
	const auto clearChatsBtn = chatsActions->add<Ui::LinkButton>(
		Tr(u"Clear", u"Очистить"),
		st::boxLinkButton);
	const auto chatsSummary = chatsInner->add(
		object_ptr<Ui::FlatLabel>(
			chatsInner,
			selectedChats->value() | rpl::map([](const QJsonArray &list) {
				return details::SelectedChatsText(list);
			}),
			st::ovygramMessageInfoCaption),
		style::margins(0, style::ConvertScale(6), 0, 0));
	(void)chatsSummary;

	selectedChats->value() | rpl::on_next([=](const QJsonArray &list) {
		chooseChatsBtn->setText(list.isEmpty()
			? Tr(u"Choose chats…", u"Выбрать чаты…")
			: Tr(u"Edit chats (%1)…", u"Изменить чаты (%1)…").arg(list.size()));
		clearChatsBtn->setVisible(!list.isEmpty());
		if (chatsActions->width() > 0) {
			chatsActions->resizeToWidth(chatsActions->width());
		}
	}, box->lifetime());

	clearChatsBtn->addClickHandler([=] {
		*selectedChats = QJsonArray();
	});
	chooseChatsBtn->addClickHandler([=] {
		if (!pickChats) {
			return;
		}
		pickChats(
			chatScope->current(),
			selectedChats->current(),
			crl::guard(box, [=](QJsonArray updated) {
				*selectedChats = std::move(updated);
			}));
	});
	chatsWrap->toggle(initialScope != 0, anim::type::instant);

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

	section(u"Notification text"_q, u"Текст уведомления"_q);
	const auto templateField = box->addRow(object_ptr<Ui::InputField>(
		box,
		st::defaultInputField,
		Ui::InputField::Mode::MultiLine,
		TrValue(
			u"Custom text (leave empty for default)"_q,
			u"Свой текст (пусто — по умолчанию)"_q),
		rule.value("template").toString()));
	templateField->setMaxLength(1000);
	templateField->setAccessibleName(Tr(u"Notification text", u"Текст уведомления"));

	box->addSkip(style::ConvertScale(8));
	const auto chips = box->addRow(object_ptr<details::WrapRow>(box, 6, 6));
	for (const auto &token : {
			u"{keyword}"_q,
			u"{chat}"_q,
			u"{link}"_q,
			u"{sender}"_q,
			u"{text}"_q }) {
		chips->add<details::TokenChip>(token, [=] {
			auto cursor = templateField->textCursor();
			cursor.insertText(token);
			templateField->setTextCursor(cursor);
			templateField->setFocusFast();
		});
	}
	box->addSkip(style::ConvertScale(6));
	box->addRow(object_ptr<Ui::FlatLabel>(
		box,
		TrValue(
			u"{keyword} — word · {chat} — chat · {link} — link · {sender} — sender · {text} — message"_q,
			u"{keyword} — слово · {chat} — чат · {link} — ссылка · {sender} — автор · {text} — текст"_q),
		st::ovygramMessageInfoCaption));

	const auto previewText = box->lifetime().make_state<rpl::variable<QString>>(QString());
	const auto refreshPreview = [=] {
		const auto templ = templateField->getLastText();
		const auto mode = destination->current();
		if (mode == 0 && templ.trimmed().isEmpty()) {
			*previewText = Tr(
				u"Standard Telegram notification"_q,
				u"Стандартное уведомление Telegram"_q);
			return;
		}
		auto sampleChat = Tr(u"Work", u"Работа");
		if (chatScope->current() == int(ChatScope::Include) && !selectedChats->current().isEmpty()) {
			const auto first = selectedChats->current().first().toObject().value("name").toString().trimmed();
			if (!first.isEmpty()) {
				sampleChat = first;
			}
		}
		auto sampleKeyword = QString();
		for (const auto &row : *patternRows) {
			if (row) {
				if (const auto text = row->field()->getLastText().trimmed(); !text.isEmpty()) {
					sampleKeyword = text;
					break;
				}
			}
		}
		if (sampleKeyword.isEmpty()) {
			sampleKeyword = Tr(u"Meeting", u"Встреча");
		}
		*previewText = FormatAlertText(templ, TemplateValues{
			.keyword = sampleKeyword,
			.chat = sampleChat,
			.link = u"https://t.me/c/123456/42"_q,
			.sender = Tr(u"Anna", u"Анна"),
			.text = Tr(u"Meeting moved to 15:00", u"Встреча перенесена на 15:00"),
		});
	};
	*onPatternChanged = refreshPreview;
	refreshPreview();

	templateField->changes() | rpl::on_next(refreshPreview, box->lifetime());
	selectedChats->changes() | rpl::on_next([=](const QJsonArray &) {
		refreshPreview();
	}, box->lifetime());
	chatScope->setChangedCallback([=](int value) {
		chatsWrap->toggle(value != 0, anim::type::normal);
		refreshPreview();
	});
	destination->setChangedCallback([=](int) {
		refreshPreview();
	});

	box->addSkip(style::ConvertScale(10));
	box->addRow(object_ptr<details::PreviewCard>(
		box,
		TrValue(u"Preview"_q, u"Предпросмотр"_q),
		previewText->value()));

	box->addSkip(style::ConvertScale(10));
	box->addRow(object_ptr<Ui::FlatLabel>(box, TrValue(
		u"Chat alerts send the formatted text to the chosen destination. Other recipients may see it."_q,
		u"В выбранный чат отправится сформированный текст уведомления. Его увидят получатели."_q),
		st::ovygramMessageInfoCaption));

	box->addButton(TrValue(u"Save"_q, u"Сохранить"_q), [=] {
		pruneRows();
		auto updated = rule;
		updated.insert("exclude", exclude->getLastText().trimmed());
		updated.insert("enabled", enabled->checked());
		updated.insert("regex", regex->checked());
		updated.insert("similar", similar->checked() && !regex->checked());
		updated.insert("whole", whole->checked() && !regex->checked());
		updated.insert("case", sensitive->checked());
		updated.insert("mode", destination->current());

		auto collected = QStringList();
		for (const auto &row : *patternRows) {
			if (!row) {
				continue;
			}
			const auto text = row->field()->getLastText().trimmed();
			if (text.isEmpty()) {
				continue;
			}
			if (!Expression(updated, text).isValid()
					|| (updated.value("similar").toBool() && Phrase(text, false).isEmpty())) {
				row->field()->showError();
				box->showToast(Tr(u"Check the pattern", u"Проверьте выражение"));
				return;
			}
			if (!collected.contains(text)) {
				collected.push_back(text);
			}
		}
		if (collected.isEmpty()) {
			if (!patternRows->empty() && (*patternRows)[0]) {
				(*patternRows)[0]->field()->showError();
			}
			box->showToast(Tr(u"Check the pattern", u"Проверьте выражение"));
			return;
		}
		updated.insert("pattern", collected.first());
		if (collected.size() > 1) {
			auto list = QJsonArray();
			for (const auto &entry : collected) {
				list.push_back(entry);
			}
			updated.insert("patterns", list);
		} else {
			updated.remove("patterns");
		}

		const auto scope = chatScope->current();
		updated.insert("chatScope", scope);
		if (scope != 0) {
			if (selectedChats->current().isEmpty()) {
				box->showToast(Tr(u"Select at least one chat", u"Выберите хотя бы один чат"));
				return;
			}
			updated.insert("chats", selectedChats->current());
		} else {
			updated.remove("chats");
		}

		const auto templ = templateField->getLastText();
		if (templ.trimmed().isEmpty()) {
			updated.remove("template");
		} else {
			updated.insert("template", templ);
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
