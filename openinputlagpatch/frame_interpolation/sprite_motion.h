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

	// A reused VM address is only continuous while the sprite ID also matches.
	struct SpriteSample {
		SpriteMotion motion;
		unsigned id;

		bool Measure(unsigned frame, void* vm, unsigned sprite_id, float* xy) {
			if (motion.sprite != vm || id != sprite_id) {
				motion.sprite = vm;
				motion.frame = frame;
				id = sprite_id;
			}
			motion.Measure(frame, xy[0], xy[1], 48.0f);
			return motion.delta_x != 0 || motion.delta_y != 0;
		}
	};

	// A draw can overwrite the VM copies of the object's position. Save
	// all of them, but project only the source the draw reads.
	template<size_t Axes, size_t Count>
	struct SavedPositions {
		float* address[Count];
		float saved[Count][Axes];

		void Capture() {
			for (size_t i = 0; i < Count; ++i)
				for (size_t axis = 0; axis < Axes; ++axis)
					saved[i][axis] = address[i][axis];
		}

		void Restore() const {
			for (size_t i = 0; i < Count; ++i)
				for (size_t axis = 0; axis < Axes; ++axis)
					address[i][axis] = saved[i][axis];
		}
	};

	template<size_t N>
	struct SpriteBatch {
		struct Move {
			float* xy;
			const SpriteMotion* motion;
		};
		Move moves[N];
		size_t count;

		void Track(SpriteSample& sample, unsigned frame, char* vm, unsigned id, size_t offset) {
			if (vm && sample.Measure(frame, vm, id, (float*)(vm + offset)))
				moves[count++] = { (float*)(vm + offset), &sample.motion };
		}

		void Apply(float t) const {
			for (size_t i = 0; i < count; ++i) {
				const auto& m = moves[i];
				m.xy[0] = m.motion->last_x + t * m.motion->delta_x;
				m.xy[1] = m.motion->last_y + t * m.motion->delta_y;
			}
		}

		void Restore() const {
			for (size_t i = count; i; --i) {
				const auto& m = moves[i - 1];
				m.xy[0] = m.motion->last_x;
				m.xy[1] = m.motion->last_y;
			}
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
