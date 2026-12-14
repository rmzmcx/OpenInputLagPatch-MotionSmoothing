#include "presentation_schedule.h"
#include "interpolation_diag.h"

namespace FrameInterpolation {
	unsigned int Schedule::Plan(double rate, double fps, LARGE_INTEGER& spacing) {
		InterpolationDiag::BeginFrame();
		spacing.QuadPart = 0;
		if (rate != last_rate || fps != last_fps || rate <= fps || fps <= 0)
			phase = 0;
		last_rate = rate;
		last_fps = fps;
		if (rate <= fps || fps <= 0)
			return 0;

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
		if (count)
			spacing.QuadPart = Limiter::FrameWait().QuadPart / (count + 1);
		return spacing.QuadPart > 0 ? count : 0;
	}

	bool Batch::Next(float& fraction) {
		if (index >= count)
			return false;
		LARGE_INTEGER target;
		target.QuadPart = base.QuadPart + spacing.QuadPart * (index + 1);
		if (!Limiter::WaitForExtra(target, latest_start))
			return false;
		fraction = (float)++index / (float)(count + 1);
		return true;
	}
}
