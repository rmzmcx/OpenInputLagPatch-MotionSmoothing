#pragma once

#include "presentation_schedule.h"
#include "interpolation_diag.h"

namespace FrameInterpolation {
	enum class Result { Presented, Skip, Stop };

	Batch Begin(bool ready, LARGE_INTEGER base);

	// A game can reject a single pass (th143) or stop the entire batch (th125,
	// failed cache replay). Record the start time only for completed passes.
	template<class Draw>
	unsigned int Run(bool ready, LARGE_INTEGER base, Draw draw,
		unsigned int& presents, LARGE_INTEGER* times, unsigned int capacity) {
		Batch batch = Begin(ready, base);
		float t;
		while (batch.Next(t)) {
			const Result result = draw(t);
			if (result == Result::Stop)
				break;
			if (result == Result::Presented) {
				batch.budget->Completed(batch.started);
				if (presents < capacity)
					times[presents] = batch.started;
				++presents;
			}
		}
		InterpolationDiag::NoteExtras(batch.count, batch.count - (presents - 1));
		return batch.count;
	}

	template<class Draw>
	unsigned int Run(bool ready, LARGE_INTEGER base, Draw draw) {
		InterpolationDiag::Frame frame = {};
		frame.base = frame.present_time[0] = base;
		frame.presents = 1;
		const unsigned int requested = Run(ready, base, draw,
			frame.presents, frame.present_time, InterpolationDiag::MaxTimes);
		InterpolationDiag::Record(frame);
		return requested;
	}

	template<class Draw, size_t N>
	unsigned int Run(bool ready, LARGE_INTEGER base, Draw draw,
		unsigned int& presents, LARGE_INTEGER (&times)[N]) {
		return Run(ready, base, draw, presents, times, (unsigned int)N);
	}
}
