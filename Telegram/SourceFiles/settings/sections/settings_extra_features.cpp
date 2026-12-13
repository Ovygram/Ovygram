#include "settings/sections/settings_extra_features.h"
#include "ovygram/secret_chats.h"
#include "config.h"
#include "settings.h"
#include "main/main_session.h"
#include "data/data_user.h"
#include "storage/storage_account.h"
#include "QtCore/QCoreApplication"
#include "QtCore/QRandomGenerator"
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
		[=] { Ovygram::Keywords::Setup(layout, controller); },
		[controller] {
			controller->show(Box([=](not_null<Ui::GenericBox*> box) {
				Ovygram::ProtectSurface(box);
				auto config = Ovygram::SecretChats::Config();
#ifdef OVYGRAM_TDJSON_SHA256
				auto &session = controller->session();
				config.userId = session.userId().bare;
				config.phone = session.user()->phone();
				config.test = session.isTestMode();
				config.apiId = ApiId;
				config.apiHash = QString::fromLatin1(ApiHash);
				config.directory = cWorkingDir() + u"tdata/secret-%1"_q.arg(session.uniqueId());
				config.library = QCoreApplication::applicationDirPath()
#ifdef Q_OS_WIN
					+ u"/python/tdjson.dll"_q;
#else
					+ u"/python/tdjson.so"_q;
#endif
				config.sha256 = OVYGRAM_TDJSON_SHA256;
				config.key = session.local().readPref<QByteArray>("ovygram.tdKey");
				if (config.key.isEmpty()) {
					for (auto i = 0; i < 8; ++i) {
						const auto value = QRandomGenerator::system()->generate();
						config.key.append(reinterpret_cast<const char*>(&value), sizeof(value));
					}
					session.local().writePref<QByteArray>("ovygram.tdKey", config.key);
				}
#endif
				box->lifetime().make_state<Ovygram::SecretChats::Client>(box, std::move(config));
			}));
		});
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
