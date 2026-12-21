#pragma once

#include <stdint.h>

namespace FrameInterpolation {
	// Both engines share the spawn/despawn rates but handle unknown slots differently.
	inline float BulletScale(uint16_t state, float unknown) {
		switch (state) {
		case 0: return 0.0f;
		case 1: return 1.0f;
		case 2:
		case 5: return 0.5f;
		case 3: return 0.4f;
		case 4: return 1.0f / 3.0f;
		default: return unknown;
		}
	}

	inline void AdvanceBullet(float* position, const float* velocity, float scale, float t) {
		for (unsigned int axis = 0; axis < 3; ++axis)
			position[axis] += velocity[axis] * scale * t;
	}

	// th06c rejects jumps beyond a single turn. th06nc accepts accumulated angles.
	inline float WrapAngleStep(float step, bool accumulated = false) {
		constexpr float pi = 3.1415926536f;
		do {
			if (step > pi)
				step -= 2 * pi;
			else if (step < -pi)
				step += 2 * pi;
			else
				break;
		} while (accumulated);
		return step;
	}
}
