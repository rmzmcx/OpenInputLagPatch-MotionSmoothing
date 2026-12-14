#pragma once

#include <Windows.h>
#include "limiter.h"

namespace FrameInterpolation {
	// One schedule per game. Only the fractional phase crosses logic frames.
	struct Schedule {
		double phase = 0;
		double last_rate = 0;
		double last_fps = 0;

		unsigned int Plan(double rate, double fps, LARGE_INTEGER& spacing);
	};

	inline LONGLONG LatestStart(LONGLONG start, LONGLONG work) {
		return start > 0 && work > 0 ? start + Limiter::FrameWait().QuadPart - work : 0;
	}

	struct Batch {
		LARGE_INTEGER base;
		LARGE_INTEGER spacing;
		LONGLONG latest_start;
		unsigned int count;
		unsigned int index = 0;

		bool Next(float& fraction);
	};
}
