#pragma once

#include <stdio.h>

namespace InterpolationDiag {
	enum class Object {
		PlayerBody,
		PlayerOptions,
		PlayerShots,
		EnemyBullets,
		EnemyLasers,
		Count,
	};

	void BeginFrame();
	void Report(unsigned int body, unsigned int options, unsigned int shots,
		unsigned int bullets, unsigned int lasers);
	unsigned int Count(Object object);

	// Completed counts draw callbacks. Actual screen flips are tracked by the game hook.
	void NotePlan(unsigned int count);
	void NoteCompleted();
	void NoteLate(unsigned int count);
	unsigned long long Completed();
	void WriteTotals(FILE* file);
}
