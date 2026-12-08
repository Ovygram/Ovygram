#include "ovygram/extra_features.h"

#include "ovygram/i18n_rpl.h"
#include "ui/layers/generic_box.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/popup_menu.h"
#include "ui/wrap/vertical_layout.h"
#include "styles/style_menu_icons.h"
#include "styles/style_boxes.h"
#include "styles/style_plugin_management.h"

namespace Ovygram {

void BuildExtraFeatures(
		not_null<Ui::VerticalLayout*> layout,
		bool captureSupported,
		Fn<rpl::producer<bool>(ExtraFeature)> value,
		Fn<void(ExtraFeature, bool)> set,
		Fn<void(Fn<void(not_null<Ui::GenericBox*>)>)> open) {
	const auto add = [&](ExtraFeature feature, QString en, QString ru) {
		const auto button = layout->add(object_ptr<Ui::SettingsButton>(
			layout, TrValue(std::move(en), std::move(ru)),
			st::settingsPluginSettingRow));
		button->toggleOn(value(feature));
		button->toggledChanges() | rpl::on_next([=](bool enabled) {
			set(feature, enabled);
		}, button->lifetime());
	};
	add(ExtraFeature::ForwardFromAccount,
		u"Forward from another account"_q, u"Пересылка с другого аккаунта"_q);
	if (captureSupported) {
		add(ExtraFeature::HideFromCapture,
			u"Hide window from capture"_q, u"Скрывать окно от захвата"_q);
	} else {
		layout->add(object_ptr<Ui::FlatLabel>(layout, TrValue(
			u"Window capture protection is unavailable on this platform."_q,
			u"Защита окна от захвата недоступна на этой платформе."_q),
			st::boxLabel), st::settingsPluginTextMargin);
	}
	add(ExtraFeature::LinkDestinations,
		u"Show destinations of suspicious links"_q,
		u"Показывать адрес подозрительных ссылок"_q);
	add(ExtraFeature::PollResults, u"Poll results before voting"_q,
		u"Результаты опросов до голосования"_q);
	const auto protectedMedia = ExtraFeature::SaveProtectedMedia;
	const auto button = layout->add(object_ptr<Ui::SettingsButton>(
		layout, TrValue(u"Copy and forward content"_q,
			u"Копирование и пересылка контента"_q),
		st::settingsPluginSettingRow));
	button->toggleOn(value(protectedMedia), true);
	button->addClickHandler([=] {
		if (button->toggled()) {
			set(protectedMedia, false);
		} else {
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
		}
	});
}

void AddHistoryStartAction(not_null<Ui::PopupMenu*> menu, Fn<void()> click) {
	menu->addAction(Tr(u"Go to beginning", u"В начало чата"),
		std::move(click), &st::ovygramMenuIconHistoryStart);
}

QString FormatInlinePollVotes(int percent, const QString &votes) {
	return QString::number(percent) + u"% · "_q + votes;
}

} // namespace Ovygram
