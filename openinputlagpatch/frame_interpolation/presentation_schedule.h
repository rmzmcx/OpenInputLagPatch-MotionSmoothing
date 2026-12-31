#pragma once

#include <Windows.h>
#include "limiter.h"
#include "frame_budget.h"

namespace FrameInterpolation {
	struct Batch {
		LARGE_INTEGER base;
		LARGE_INTEGER spacing;
		LARGE_INTEGER started;
		FrameBudget* budget;
		LONGLONG deadline;
		unsigned int count;
		unsigned int index = 0;

		bool Next(float& fraction);
	};

	// A game selects its renderer at startup. Keep its forecast across
	// batches, including fractional-rate frames with no scheduled extra.
	struct Schedule {
		double phase = 0;
		double last_rate = 0;
		double last_fps = 0;
		FrameBudget budget;

		Batch Plan(double rate, double fps, LARGE_INTEGER base);
	};
}
