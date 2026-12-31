#include "frame_budget.h"
#include <cmath>

namespace FrameInterpolation {
	static double MinimumMargin() {
		LARGE_INTEGER frequency;
		QueryPerformanceFrequency(&frequency);
		return frequency.QuadPart / 5000.0; // 0.2 ms
	}

	static double Elapsed(LARGE_INTEGER started) {
		LARGE_INTEGER end;
		QueryPerformanceCounter(&end);
		return double(end.QuadPart - started.QuadPart);
	}

	void FrameBudget::Seed(LONGLONG original) {
		// Only the first attempt needs a proxy. A rejected estimate must be
		// allowed to decay even before we get the first real sample.
		if (!sampled && cost == 0 && original > 0)
			cost = double(original);
	}

	LONGLONG FrameBudget::Required() const {
		static const double minimum = MinimumMargin();
		const double margin = 2 * underestimate;
		return LONGLONG(std::ceil(cost + restore + (margin > minimum ? margin : minimum)));
	}

	void FrameBudget::Completed(LARGE_INTEGER started) {
		const double actual = Elapsed(started);
		missed = 0;
		if (!sampled) {
			cost = actual;
			sampled = true;
			return;
		}
		// Track the positive error against the previous forecast. React to
		// rising load quickly, but give a cheaper pass less weight.
		const double error = actual - cost;
		underestimate += 0.125 * ((error > 0 ? error : 0) - underestimate);
		cost += (error > 0 ? 0.75 : 0.125) * error;
	}

	void FrameBudget::Restored(LARGE_INTEGER started) {
		// One restore after the batch, even when its last draw was skipped.
		const double actual = Elapsed(started);
		restore += (actual > restore ? 0.75 : 0.125) * (actual - restore);
	}

	void FrameBudget::MissedBatch() {
		// Without a new sample a single stall could otherwise lock out all
		// future draws. Never discount the cost for skipping only a late tail.
		if (++missed == 8) {
			missed = 0;
			cost *= 0.75;
			underestimate *= 0.75;
			restore *= 0.75;
		}
	}
}
