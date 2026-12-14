#include "interpolation_manager.h"
#include <stdio.h>

namespace FrameInterpolation {
	Batch Begin(bool ready, LARGE_INTEGER base, LONGLONG work) {
		static Schedule schedule;
		const double rate = ready && Limiter::InterpolationAllowed() ? Limiter::PresentRate() : 0;
		const double fps = Limiter::game_fps;
		static bool printed = false;
		if (!printed && rate > 0 && fps > 0) {
			printed = true;
			printf("Frame interpolation: %.1f presentations per second (%.2f per game frame)\n",
				rate, rate / fps);
		}
		Batch batch = {};
		batch.base = base;
		batch.count = schedule.Plan(rate, fps, batch.spacing);
		batch.latest_start = LatestStart(Limiter::FrameStart().QuadPart, work);
		return batch;
	}
}
