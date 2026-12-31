#pragma once

#include "presentation_schedule.h"
#include "interpolation_diag.h"

namespace FrameInterpolation {
	double Phase();
	void ResetPhase();
	Batch Begin(bool eligible, LARGE_INTEGER base);
	bool CanSaveSnapshot(const Batch& batch);

	// The caller owns the draw state for the whole batch, including early exits.
	template<class Draw>
	void Run(Batch& batch, Draw draw) {
		float t;
		while (batch.Next(t)) {
			if (!draw(t))
				return;
			batch.budget->Completed(batch.started);
			InterpolationDiag::NoteCompleted();
		}
		if (batch.index < batch.count)
			InterpolationDiag::NoteLate(batch.count - batch.index);
	}
}
