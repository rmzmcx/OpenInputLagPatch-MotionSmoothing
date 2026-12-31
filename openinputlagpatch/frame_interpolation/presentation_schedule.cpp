#include "presentation_schedule.h"
#include "interpolation_diag.h"

namespace FrameInterpolation {
	Batch Schedule::Plan(double rate, double fps, LARGE_INTEGER base) {
		InterpolationDiag::BeginFrame();
		Batch batch = {};
		batch.deadline = Limiter::TakeFrameDeadline();
		if (rate != last_rate || fps != last_fps) {
			phase = 0;
			budget = {};
		}
		last_rate = rate;
		last_fps = fps;
		if (rate <= fps || fps <= 0)
			return {};

		// The normal present already accounts for one picture. Discard excess
		// demand at the cap so a slow frame cannot trigger a later burst.
		phase += rate / fps - 1.0;
		unsigned int count = 0;
		while (phase >= 1.0 - 1e-9 && count < 32) {
			phase -= 1.0;
			++count;
		}
		if (phase < 0 || phase >= 1.0)
			phase = 0;
		if (!count)
			return {};
		batch.spacing.QuadPart = Limiter::FrameWait().QuadPart / (count + 1);
		if (batch.spacing.QuadPart <= 0)
			return {};
		batch.base = base;
		batch.count = count;
		batch.budget = &budget;
		if (batch.deadline)
			budget.Seed(base.QuadPart - Limiter::FrameStart().QuadPart);
		return batch;
	}

	bool Batch::Next(float& fraction) {
		if (index >= count || !deadline)
			return false;
		LARGE_INTEGER target;
		target.QuadPart = base.QuadPart + spacing.QuadPart * (index + 1);
		// A slow extra immediately changes the budget for the next one.
		if (!Limiter::WaitForExtra(target, deadline - budget->Required(), started)) {
			if (!index)
				budget->MissedBatch();
			return false;
		}
		fraction = (float)++index / (float)(count + 1);
		return true;
	}
}
