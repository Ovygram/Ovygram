#include "ovygram/extra_features.h"

#include "core/application.h"
#include "core/core_settings.h"
#include "history/history_item.h"
#include "data/data_media_types.h"

#include <rpl/rpl.h>

namespace Ovygram {
namespace {

[[nodiscard]] std::string_view Key(ExtraFeature feature) {
	switch (feature) {
	case ExtraFeature::ForwardFromAccount: return "ovygram.forwardFromAccount";
	case ExtraFeature::HideFromCapture: return "ovygram.hideFromCapture";
	case ExtraFeature::LinkDestinations: return "ovygram.linkDestinations";
	case ExtraFeature::PollResults: return "ovygram.pollResults";
	case ExtraFeature::SaveProtectedMedia: return "ovygram.saveProtectedMedia";
	}
	Unexpected("Unknown Ovygram feature.");
}

[[nodiscard]] rpl::event_stream<ExtraFeature> &Changes() {
	static auto events = rpl::event_stream<ExtraFeature>();
	return events;
}

} // namespace

bool ExtraFeatureEnabled(ExtraFeature feature) {
	return Core::App().settings().readPref<bool>(Key(feature), false);
}

rpl::producer<bool> ExtraFeatureValue(ExtraFeature feature) {
	return Changes().events_starting_with_copy(feature) | rpl::filter([=](auto changed) {
		return changed == feature;
	}) | rpl::map([=] {
		return ExtraFeatureEnabled(feature);
	}) | rpl::distinct_until_changed();
}

void SetExtraFeatureEnabled(ExtraFeature feature, bool enabled) {
	if (ExtraFeatureEnabled(feature) == enabled) {
		return;
	}
	Core::App().settings().writePref<bool>(Key(feature), enabled);
	Core::App().saveSettingsDelayed();
	Changes().fire_copy(feature);
}

bool CanSaveProtectedMedia(HistoryItem *item) {
	if (!ExtraFeatureEnabled(ExtraFeature::SaveProtectedMedia) || !item) {
		return false;
	}
	const auto media = item->media();
	return media
		&& (media->photo() || media->document())
		&& !item->isEphemeral()
		&& !media->ttlSeconds()
		&& !media->invoice();
}

} // namespace Ovygram
