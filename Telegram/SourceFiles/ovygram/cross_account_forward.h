#pragma once

#include "api/api_common.h"
#include "base/object_ptr.h"
#include "data/data_drafts.h"
#include "data/data_msg_id.h"
#include "ovygram/forward_account_strip.h"
#include "ui/text/text_entity.h"

#include <optional>
#include <vector>

namespace Data {
class Thread;
} // namespace Data

namespace Main {
class Session;
} // namespace Main

namespace Ui {
class RpWidget;
class Show;
} // namespace Ui

namespace Ovygram {

[[nodiscard]] std::vector<not_null<Main::Session*>> AuthedSessions(
	not_null<Main::Session*> sourceSession);

[[nodiscard]] object_ptr<ForwardAccountStrip> CreateForwardAccountStrip(
	not_null<Ui::RpWidget*> parent,
	not_null<Main::Session*> sourceSession,
	not_null<Main::Session*> selectedSession,
	Fn<void(not_null<Main::Session*>)> onSelect,
	const style::color *bgOverride = nullptr);

struct CrossAccountForwardRequest {
	std::shared_ptr<Ui::Show> show;
	not_null<Main::Session*> sourceSession;
	not_null<Main::Session*> targetSession;
	MessageIdsList msgIds;
	std::vector<not_null<Data::Thread*>> targets;
	TextWithTags comment;
	Api::SendOptions options;
	Data::ForwardOptions forwardOptions = Data::ForwardOptions::PreserveInfo;
	std::optional<TimeId> videoTimestamp;
	Fn<void()> done;
};

void ForwardMessagesAcrossAccounts(CrossAccountForwardRequest &&request);

} // namespace Ovygram
