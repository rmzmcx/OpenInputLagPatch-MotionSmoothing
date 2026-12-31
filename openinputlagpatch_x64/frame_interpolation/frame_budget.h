#pragma once

#include <Windows.h>

namespace FrameInterpolation {
	// All costs are QPC ticks. One history belongs to the active renderer.
	class FrameBudget {
	public:
		void Seed(LONGLONG original);
		LONGLONG Required() const;
		void Completed(LARGE_INTEGER started);
		void Restored(LARGE_INTEGER started);
		void MissedBatch();

	private:
		double cost = 0;
		double underestimate = 0;
		double restore = 0;
		unsigned int missed = 0;
		bool sampled = false;
	};
}
