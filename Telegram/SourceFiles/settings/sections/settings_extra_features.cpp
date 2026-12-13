#include "settings/sections/settings_extra_features.h"
#include <QtCore/QTimer>
#include "ovygram/keywords.h"
#include "styles/style_plugin_management.h"
#include "ui/widgets/buttons.h"

#include "ovygram/extra_features.h"
#include "ovygram/i18n_rpl.h"
#include "ovygram/protected_ui.h"
#include "platform/platform_specific.h"
#include "settings/settings_common_session.h"
#include "ui/layers/generic_box.h"
#include "ui/ui_utility.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"

namespace Settings {
namespace {

using Page = Ovygram::FeaturePage;
constexpr auto kCategories = Ovygram::ExtraFeature::ShowSettingsCategories;

void FillFeaturePage(
		not_null<Ui::VerticalLayout*> layout,
		not_null<Window::SessionController*> controller,
		Page page) {
	Ovygram::BuildExtraFeatures(
		page,
		layout,
		Ovygram::ExtraFeatureEnabled(kCategories),
		Platform::ScreenshotProtectionSupported(),
		Ovygram::ExtraFeatureValue,
		Ovygram::SetExtraFeatureEnabled,
		[controller](Fn<void(not_null<Ui::GenericBox*>)> build) {
			controller->show(Box([build = std::move(build)](not_null<Ui::GenericBox*> box) {
				Ovygram::ProtectSurface(box);
				build(box);
			}), Ui::LayerOption::KeepOther);
		},
		Ovygram::ForwardedDateOptionsValue,
		Ovygram::SetForwardedDateOptions,
		[=] { Ovygram::Keywords::Setup(layout, controller); });
}

template <Page page>
class FeatureSection final : public Section<FeatureSection<page>> {
	using Base = Section<FeatureSection<page>>;

public:
	FeatureSection(
		QWidget *parent,
		not_null<Window::SessionController*> controller)
	: Base(parent, controller) {
		Ovygram::ProtectSurface(this);
		const auto layout = Ui::CreateChild<Ui::VerticalLayout>(this);
		FillFeaturePage(layout, controller, page);
		Ui::ResizeFitChild(this, layout);
	}

	rpl::producer<> sectionShowBack() override {
		if constexpr (page == Page::Keywords) {
			return nullptr;
		}
		return Ovygram::ExtraFeatureValue(kCategories)
			| rpl::skip(1)
			| rpl::filter([](bool grouped) { return !grouped; })
			| rpl::to_empty;
	}

	rpl::producer<QString> title() override {
		return Ovygram::FeaturePageTitle(page);
	}
};

Type FeatureSectionId(Page page) {
	switch (page) {
	case Page::Chats: return FeatureSection<Page::Chats>::Id();
	case Page::Appearance: return FeatureSection<Page::Appearance>::Id();
	case Page::Privacy: return FeatureSection<Page::Privacy>::Id();
	case Page::Keywords: return FeatureSection<Page::Keywords>::Id();
	}
	Unexpected("Unknown extra features page.");
}

class ExtraFeatures final : public Section<ExtraFeatures> {
public:
	ExtraFeatures(
		QWidget *parent,
		not_null<Window::SessionController*> controller)
	: Section(parent, controller) {
		Ovygram::ProtectSurface(this);
		const auto layout = Ui::CreateChild<Ui::VerticalLayout>(this);
		const auto refresh = [=, this] {
			layout->clear();
			Ovygram::BuildFeatureMenu(
				layout,
				Ovygram::ExtraFeatureEnabled(kCategories),
				[this](Page page) { showOther(FeatureSectionId(page)); },
				[=](Page page) { FillFeaturePage(layout, controller, page); });
			layout->resizeToWidth(layout->widthNoMargins());
		};
		refresh();
		Ovygram::ExtraFeatureValue(kCategories)
			| rpl::skip(1)
			| rpl::on_next([=, this] {
				// Let the click handler finish before replacing its row.
				QTimer::singleShot(0, this, refresh);
			}, lifetime());
		Ui::ResizeFitChild(this, layout);
	}

	rpl::producer<QString> title() override {
		return Ovygram::TrValue(u"Extra features"_q, u"Дополнительные функции"_q);
	}
};

} // namespace

Type ExtraFeaturesId() {
	return ExtraFeatures::Id();
}

} // namespace Settings
