#pragma once

#include <stddef.h>

namespace FrameInterpolation {
	struct SpriteMotion {
		void* sprite;
		unsigned int frame;
		float last_x, last_y;
		float delta_x, delta_y;

		void Measure(unsigned int current, float x, float y, float limit) {
			// A missing frame breaks continuity. A large jump usually means that
			// the game recycled this sprite slot for a different object.
			const float dx = x - last_x;
			const float dy = y - last_y;
			const bool continuous = frame + 1 == current &&
				dx > -limit && dx < limit && dy > -limit && dy < limit;
			delta_x = continuous ? dx : 0.0f;
			delta_y = continuous ? dy : 0.0f;
			frame = current;
			last_x = x;
			last_y = y;
		}
	};

	// The game never announces that a sprite disappeared. Recycle the oldest
	// unused record when full, but never evict one referenced by this frame.
	template<size_t N>
	SpriteMotion* FindMotion(SpriteMotion (&records)[N], void* sprite, unsigned int frame) {
		SpriteMotion* empty = nullptr;
		SpriteMotion* oldest = nullptr;
		for (auto& motion : records) {
			if (motion.sprite == sprite)
				return &motion;
			if (!motion.sprite) {
				if (!empty)
					empty = &motion;
			} else if (motion.frame != frame && (!oldest || motion.frame < oldest->frame)) {
				oldest = &motion;
			}
		}
		auto* record = empty ? empty : oldest;
		if (record)
			*record = { sprite, 0, 0, 0, 0, 0 };
		return record;
	}
}
