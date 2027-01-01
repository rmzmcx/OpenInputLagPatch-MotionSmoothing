#pragma once

#include <cmath>

namespace FrameInterpolation {
	// The engine can skip up to two draws between updates. A zero scale
	// explicitly stops motion in th10. Later games handle the hold separately.
	inline float ProjectileStep(float t, unsigned int skipped, float scale, bool zero_stops = false) {
		if (skipped > 2)
			skipped = 2;
		if (!(scale > 0.0f || (zero_stops && scale == 0.0f)) || scale > 2.0f)
			scale = 1.0f;
		return t * (float)(skipped + 1) * scale;
	}

	inline float BulletStepFactor(unsigned short state, int timer) {
		switch (state) {
		case 1: return 1.0f;
		case 2:
		case 3: return 0.5f;
		case 5: return timer >= 3 ? 0.5f : 0.0f;
		default: return 0.0f;
		}
	}

	inline void AdvancePosition(float* xyz, const float* velocity, float step) {
		for (int i = 0; i < 3; ++i)
			xyz[i] += velocity[i] * step;
	}

	// A straight laser starts with an origin, a velocity, an angle and
	// a length. Leave the game's timers and travelled distance untouched.
	struct LaserPosition {
		float* origin;
		float saved[3], angle, length;

		void Capture(float* xyz) {
			origin = xyz;
			for (int i = 0; i < 3; ++i)
				saved[i] = xyz[i];
			angle = xyz[6];
			length = xyz[7];
		}

		void Restore() const {
			for (int i = 0; i < 3; ++i)
				origin[i] = saved[i];
			origin[6] = angle;
			origin[7] = length;
		}

		void Extend(float amount, float target) {
			const float next = length + amount;
			origin[7] = next < 0 ? 0 : next > target ? target : next;
		}

		void Line(float step, float speed, float target, float range, float travelled) {
			if (length < target) {
				Extend(speed * step, target);
				return;
			}
			AdvancePosition(origin, origin + 3, step);
			if (range > 0) {
				const float remaining = range - (travelled + speed * step);
				if (remaining < length)
					origin[7] = remaining > 0 ? remaining : 0;
			}
		}

		void Infinite(float step, const float* velocity, float turn, float speed, float target) {
			AdvancePosition(origin, velocity, step);
			if (turn != 0)
				origin[6] = std::remainder(angle + turn * step, 6.283185307f);
			if (length < target)
				Extend(speed * step, target);
		}
	};
}
