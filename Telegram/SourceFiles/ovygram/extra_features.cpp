#include "ovygram/extra_features.h"

#include "base/unixtime.h"
#include "core/application.h"
#include "core/core_settings.h"
#include "data/data_document.h"
#include "history/history_item.h"
#include "data/data_media_types.h"
#include "ovygram/time_format.h"

#include <rpl/rpl.h>

namespace Ovygram {
namespace {

constexpr auto kForwardedDateStyleKey = "ovygram.forwardedDateStyle";
constexpr auto kForwardedDateAlwaysFullKey = "ovygram.forwardedDateAlwaysFull";

// The existing showPaid preference stores visibility. Invert it at the
// storage boundary in both directions so users keep their previous choice.
[[nodiscard]] constexpr bool ConvertPreference(ExtraFeature feature, bool value) {
	return (feature == ExtraFeature::HidePaid) ? !value : value;
}

[[nodiscard]] std::string_view Key(ExtraFeature feature) {
	switch (feature) {
	case ExtraFeature::PauseRound: return "ovygram.pauseRound";
	case ExtraFeature::NoPreview: return "ovygram.noPreview";
	case ExtraFeature::LocalDrafts: return "ovygram.localDrafts";
	case ExtraFeature::ReviewRecording: return "ovygram.reviewRecording";
	case ExtraFeature::FastPreview: return "ovygram.fastPreview";
	case ExtraFeature::FastDownload: return "ovygram.fastDownload";
	case ExtraFeature::FastUpload: return "ovygram.fastUpload";
	case ExtraFeature::ConfirmVotes: return "ovygram.confirmVotes";
	case ExtraFeature::ShowBandwidth: return "ovygram.showBandwidth";
	case ExtraFeature::HidePaid: return "ovygram.showPaid";
	case ExtraFeature::Mutual: return "ovygram.mutual";
	case ExtraFeature::ShowSettingsCategories: return "ovygram.showSettingsCategories";
	case ExtraFeature::Count: break;
	case ExtraFeature::ForwardFromAccount: return "ovygram.forwardFromAccount";
	case ExtraFeature::HideFromCapture: return "ovygram.hideFromCapture";
	case ExtraFeature::LinkDestinations: return "ovygram.linkDestinations";
	case ExtraFeature::PollResults: return "ovygram.pollResults";
	case ExtraFeature::SaveProtectedMedia: return "ovygram.saveProtectedMedia";
	case ExtraFeature::TimestampSeconds: return "ovygram.timestampSeconds";
	case ExtraFeature::ForwardedOriginalDate: return "ovygram.forwardedOriginalDate";
	}
	Unexpected("Unknown Ovygram feature.");
}

[[nodiscard]] ForwardedDateStyle SanitizeForwardedDateStyle(int value) {
	switch (value) {
	case int(ForwardedDateStyle::InlineDot): return ForwardedDateStyle::InlineDot;
	case int(ForwardedDateStyle::TwoLines): return ForwardedDateStyle::TwoLines;
	case int(ForwardedDateStyle::CompactArrow): return ForwardedDateStyle::CompactArrow;
	case int(ForwardedDateStyle::HeaderBadge): return ForwardedDateStyle::HeaderBadge;
	case int(ForwardedDateStyle::BottomMeta): return ForwardedDateStyle::BottomMeta;
	}
	return ForwardedDateStyle::CompactArrow;
}

[[nodiscard]] rpl::event_stream<ExtraFeature> &Changes() {
	static auto events = rpl::event_stream<ExtraFeature>();
	return events;
}

[[nodiscard]] rpl::event_stream<> &ForwardedDateOptionsChanges() {
	static auto events = rpl::event_stream<>();
	return events;
}

} // namespace

bool ExtraFeatureEnabled(ExtraFeature feature) {
#ifndef OVYGRAM_ENABLED
	return false;
#endif
	if (!Core::IsAppLaunched()) {
		return false;
	}
	return ConvertPreference(feature, Core::App().settings().readPref<bool>(Key(feature), false));
}

rpl::producer<bool> ExtraFeatureValue(ExtraFeature feature) {
	return Changes().events_starting_with_copy(feature) | rpl::filter([=](auto changed) {
		return changed == feature;
	}) | rpl::map([=] {
		return ExtraFeatureEnabled(feature);
	}) | rpl::distinct_until_changed();
}

void SetExtraFeatureEnabled(ExtraFeature feature, bool enabled) {
	if (!Core::IsAppLaunched() || ExtraFeatureEnabled(feature) == enabled) {
		return;
	}
	Core::App().settings().writePref<bool>(Key(feature), ConvertPreference(feature, enabled));
	Core::App().saveSettingsDelayed();
	Changes().fire_copy(feature);
}

ForwardedDateOptions CurrentForwardedDateOptions() {
	if (!Core::IsAppLaunched()) {
		return {};
	}
	auto &settings = Core::App().settings();
	return {
		.style = SanitizeForwardedDateStyle(settings.readPref<int>(
			kForwardedDateStyleKey,
			int(ForwardedDateStyle::CompactArrow))),
		.alwaysFull = settings.readPref<bool>(kForwardedDateAlwaysFullKey, true),
	};
}

rpl::producer<ForwardedDateOptions> ForwardedDateOptionsValue() {
	return ForwardedDateOptionsChanges().events_starting_with({}) | rpl::map([] {
		return CurrentForwardedDateOptions();
	}) | rpl::distinct_until_changed();
}

void SetForwardedDateOptions(ForwardedDateOptions options) {
	if (!Core::IsAppLaunched() || CurrentForwardedDateOptions() == options) {
		return;
	}
	auto &settings = Core::App().settings();
	settings.writePref<int>(kForwardedDateStyleKey, int(options.style));
	settings.writePref<bool>(kForwardedDateAlwaysFullKey, options.alwaysFull);
	Core::App().saveSettingsDelayed();
	ForwardedDateOptionsChanges().fire({});
}

rpl::producer<> TimeDisplayChanges() {
	return rpl::merge(
		Changes().events() | rpl::filter([](ExtraFeature feature) {
			return feature == ExtraFeature::TimestampSeconds
				|| feature == ExtraFeature::ForwardedOriginalDate;
		}) | rpl::to_empty,
		ForwardedDateOptionsChanges().events());
}

QString FormatForwardedOriginalDate(int32 date) {
	if (!date) {
		return {};
	}
	const auto options = CurrentForwardedDateOptions();
	return FormatForwardedDate(
		base::unixtime::parse(date),
		ExtraFeatureEnabled(ExtraFeature::TimestampSeconds),
		options.alwaysFull);
}

bool CanSaveProtectedMedia(HistoryItem *item) {
	if (!ExtraFeatureEnabled(ExtraFeature::SaveProtectedMedia) || !item) {
		return false;
	}
	const auto media = item->media();
	if (!media || item->isEphemeral() || media->invoice()) {
		return false;
	}
	return media->photo() || media->document();
}

} // namespace Ovygram
