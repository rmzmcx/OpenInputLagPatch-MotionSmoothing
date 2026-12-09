#pragma once

namespace InterpolationDiag {
	enum class Object {
		PlayerBody,
		PlayerOptions,
		PlayerShots,
		EnemyBullets,
		EnemyLasers,
		Count,
	};

	struct Status {
		unsigned int objects[(int)Object::Count];
	};

	inline Status& Current() {
		static Status status = {};
		return status;
	}

	inline void BeginFrame() {
		Status& status = Current();
		for (unsigned int& object : status.objects)
			object = 0;
	}

	inline void Report(unsigned int body, unsigned int options, unsigned int shots,
		unsigned int bullets, unsigned int lasers) {
		Status& status = Current();
		status.objects[(int)Object::PlayerBody] = body;
		status.objects[(int)Object::PlayerOptions] = options;
		status.objects[(int)Object::PlayerShots] = shots;
		status.objects[(int)Object::EnemyBullets] = bullets;
		status.objects[(int)Object::EnemyLasers] = lasers;
	}

	inline unsigned int Count(Object object) {
		return Current().objects[(int)object];
	}
}
