#include "interpolation_manager.h"

namespace FrameInterpolation {
	static Schedule schedule;

	double Phase() {
		return schedule.phase;
	}

	void ResetPhase() {
		schedule = {};
	}

	Batch Begin(bool eligible, LARGE_INTEGER base) {
		Batch batch = schedule.Plan(eligible ? Limiter::PresentRate() : 0,
			Limiter::game_fps, base);
		InterpolationDiag::NotePlan(batch.count);
		return batch;
	}

	bool CanSaveSnapshot(const Batch& batch) {
		// Both renderers save a snapshot before waiting. Time spent saving it
		// is already reflected in the actual wake-up checked by Batch::Next.
		LARGE_INTEGER now;
		QueryPerformanceCounter(&now);
		const LONGLONG latest = batch.deadline - batch.budget->Required();
		if (batch.base.QuadPart + batch.spacing.QuadPart > latest || now.QuadPart > latest) {
			if (batch.deadline)
				batch.budget->MissedBatch();
			InterpolationDiag::NoteLate(batch.count);
			return false;
		}
		return true;
	}
}
