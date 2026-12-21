#include "interpolation_manager.h"

namespace FrameInterpolation {
	static Schedule schedule;

	double Phase() {
		return schedule.phase;
	}

	void ResetPhase() {
		schedule.phase = 0.0;
	}

	Batch Begin(bool eligible, LARGE_INTEGER base, bool check_before_snapshot) {
		Batch batch = {};
		batch.count = schedule.Plan(eligible ? Limiter::PresentRate() : 0,
			Limiter::game_fps, batch.spacing);
		InterpolationDiag::NotePlan(batch.count);
		if (!batch.count)
			return batch;

		const LONGLONG start = Limiter::FrameStart().QuadPart;
		const LONGLONG work = base.QuadPart - start;
		batch.base = base;
		batch.latest_start = LatestStart(start, work);
		if (check_before_snapshot) {
			if (!start || work < 0)
				return {};
			if (!work)
				batch.latest_start = start + Limiter::FrameWait().QuadPart;
			if (base.QuadPart + batch.spacing.QuadPart > batch.latest_start) {
				InterpolationDiag::NoteLate(batch.count);
				return {};
			}
		}
		return batch;
	}
}
