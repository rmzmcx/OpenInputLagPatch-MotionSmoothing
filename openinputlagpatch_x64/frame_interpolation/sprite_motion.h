#pragma once

#include <cmath>
#include <stdint.h>

namespace FrameInterpolation {
	// Axis limits include the boundary. Distance limits reject the boundary.
	enum class StepLimit { Axis, Distance };

	inline bool IsJump(float dx, float dy, float limit, StepLimit mode) {
		return mode == StepLimit::Axis
			? std::fabs(dx) > limit || std::fabs(dy) > limit
			: limit > 0 && dx * dx + dy * dy >= limit * limit;
	}

	struct MeasuredStep {
		float last_x, last_y;
		float step_x, step_y;
		bool known;

		void Measure(float x, float y, float limit, StepLimit mode) {
			step_x = known ? x - last_x : 0.0f;
			step_y = known ? y - last_y : 0.0f;
			if (IsJump(step_x, step_y, limit, mode))
				step_x = step_y = 0.0f;
			last_x = x;
			last_y = y;
			known = true;
		}
	};

	struct PlayerShotMotion {
		MeasuredStep step;
		float last_logical_x, last_logical_y;
		uint16_t last_type, last_state;

		// Track the drawn sprite. Logical coordinates only detect slot reuse.
		// Only th06c treats a change between active states as a new shot.
		void Measure(const float* draw, const float* logical, float limit,
			StepLimit mode, uint16_t type, uint16_t state = 0) {
			if (type != last_type || state != last_state ||
				IsJump(logical[0] - last_logical_x, logical[1] - last_logical_y, limit, mode))
				step.known = false;
			step.Measure(draw[0], draw[1], limit, mode);
			last_logical_x = logical[0];
			last_logical_y = logical[1];
			last_type = type;
			last_state = state;
		}
	};
}
