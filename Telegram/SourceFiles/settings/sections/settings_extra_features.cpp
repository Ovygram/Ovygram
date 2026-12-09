#include "settings/sections/settings_extra_features.h"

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

class ExtraFeatures final : public Section<ExtraFeatures> {
public:
	ExtraFeatures(
		QWidget *parent,
		not_null<Window::SessionController*> controller)
	: Section(parent, controller) {
		Ovygram::ProtectSurface(this);
		const auto layout = Ui::CreateChild<Ui::VerticalLayout>(this);
		Ovygram::BuildExtraFeatures(
			layout,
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
			Ovygram::SetForwardedDateOptions);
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
