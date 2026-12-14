#pragma once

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
}
