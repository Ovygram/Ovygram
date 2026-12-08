#pragma once

#include "api/api_common.h"

namespace Main { class Session; }

namespace Ovygram {
[[nodiscard]] bool NeedsForwardCopy(not_null<HistoryItem*> item);
void ForwardCopy(
	not_null<Main::Session*> session,
	Data::ResolvedForwardDraft draft,
	Api::SendAction action,
	FnMut<void()> done);
} // namespace Ovygram
