#pragma once

#include <Windows.h>

namespace InterpolationDiag {
	constexpr unsigned int MaxTimes = 8;
	struct Frame {
		LARGE_INTEGER base;
		unsigned int presents;
		LARGE_INTEGER present_time[MaxTimes];
	};

	void Record(const Frame& frame);
	unsigned int FramesRecorded();
	unsigned int HistorySize();
	const Frame& HistoryFrame(unsigned int index);
	void NoteExtras(unsigned int requested, unsigned int dropped);
	unsigned int ExtrasAsked();
	unsigned int ExtrasDropped();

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
