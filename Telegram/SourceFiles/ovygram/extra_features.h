#pragma once

#include <rpl/producer.h>

namespace Ui {
class GenericBox;
class PopupMenu;
class VerticalLayout;
} // namespace Ui

class HistoryItem;

namespace Ovygram {

enum class ExtraFeature {
	ForwardFromAccount,
	HideFromCapture,
	LinkDestinations,
	PollResults,
	SaveProtectedMedia,
	TimestampSeconds,
	ForwardedOriginalDate,
	PauseRound,
	NoPreview,
	LocalDrafts,
	ReviewRecording,
	FastPreview,
	FastDownload,
	FastUpload,
	ConfirmVotes,
	ShowBandwidth,
	ShowPaid,
	Mutual,
	ShowSettingsCategories,
	Count,
};

enum class ForwardedDateStyle {
	InlineDot,
	TwoLines,
	CompactArrow,
	HeaderBadge,
	BottomMeta,
};

struct ForwardedDateOptions {
	ForwardedDateStyle style = ForwardedDateStyle::CompactArrow;
	bool alwaysFull = true;

	friend inline bool operator==(
		const ForwardedDateOptions &,
		const ForwardedDateOptions &) = default;
};

[[nodiscard]] bool ExtraFeatureEnabled(ExtraFeature feature);
[[nodiscard]] rpl::producer<bool> ExtraFeatureValue(ExtraFeature feature);
void SetExtraFeatureEnabled(ExtraFeature feature, bool enabled);
[[nodiscard]] ForwardedDateOptions CurrentForwardedDateOptions();
[[nodiscard]] rpl::producer<ForwardedDateOptions> ForwardedDateOptionsValue();
void SetForwardedDateOptions(ForwardedDateOptions options);
[[nodiscard]] rpl::producer<> TimeDisplayChanges();
[[nodiscard]] QString FormatForwardedOriginalDate(int32 date);
[[nodiscard]] bool CanSaveProtectedMedia(HistoryItem *item);

void BuildForwardedDateSettingsBox(
	not_null<Ui::GenericBox*> box,
	rpl::producer<ForwardedDateOptions> optionsValue,
	Fn<void(ForwardedDateOptions)> setOptions,
	rpl::producer<bool> secondsValue);

enum class FeaturePage {
	Appearance,
	Chats,
	Privacy,
	Keywords,
};

[[nodiscard]] rpl::producer<QString> FeaturePageTitle(FeaturePage page);
void BuildFeatureMenu(
	not_null<Ui::VerticalLayout*> layout,
	bool categorized,
	Fn<void(FeaturePage)> navigate,
	Fn<void(FeaturePage)> fill);
void BuildExtraFeatures(
	FeaturePage page,
	not_null<Ui::VerticalLayout*> layout,
	bool categorized,
	bool captureSupported,
	Fn<rpl::producer<bool>(ExtraFeature)> value,
	Fn<void(ExtraFeature, bool)> set,
	Fn<void(Fn<void(not_null<Ui::GenericBox*>)>)> open,
	Fn<rpl::producer<ForwardedDateOptions>()> forwardedDateOptions,
	Fn<void(ForwardedDateOptions)> setForwardedDateOptions,
	Fn<void()> fillKeywords,
	Fn<void()> secretChats);
void AddHistoryStartAction(not_null<Ui::PopupMenu*> menu, Fn<void()> click);

[[nodiscard]] QString FormatInlinePollVotes(int percent, const QString &votes);

} // namespace Ovygram
