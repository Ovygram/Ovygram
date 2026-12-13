#pragma once

#include <functional>

namespace Ovygram {

struct CallSignal {
	std::function<void(int, int)> update;
	void operator()(int bars) const { update(bars, 0); }
};

inline void ReportSignal(const std::function<void(int)> &callback, int bars, float kbps) {
	if (const auto signal = callback.target<CallSignal>()) {
		signal->update(bars, int(kbps + 0.5f));
	} else {
		callback(bars);
	}
}

} // namespace Ovygram
