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
};

[[nodiscard]] bool ExtraFeatureEnabled(ExtraFeature feature);
[[nodiscard]] rpl::producer<bool> ExtraFeatureValue(ExtraFeature feature);
void SetExtraFeatureEnabled(ExtraFeature feature, bool enabled);
[[nodiscard]] bool CanSaveProtectedMedia(HistoryItem *item);

void BuildExtraFeatures(
	not_null<Ui::VerticalLayout*> layout,
	bool captureSupported,
	Fn<rpl::producer<bool>(ExtraFeature)> value,
	Fn<void(ExtraFeature, bool)> set,
	Fn<void(Fn<void(not_null<Ui::GenericBox*>)>)> open);
void AddHistoryStartAction(not_null<Ui::PopupMenu*> menu, Fn<void()> click);

[[nodiscard]] QString FormatInlinePollVotes(int percent, const QString &votes);

} // namespace Ovygram
