#include "interpolation_diag.h"

namespace InterpolationDiag {
	static unsigned int objects[(int)Object::Count];
	static struct {
		unsigned long long planned, completed, late;
	} totals;

	void BeginFrame() {
		for (unsigned int& object : objects)
			object = 0;
	}

	void Report(unsigned int body, unsigned int options, unsigned int shots,
		unsigned int bullets, unsigned int lasers) {
		objects[(int)Object::PlayerBody] = body;
		objects[(int)Object::PlayerOptions] = options;
		objects[(int)Object::PlayerShots] = shots;
		objects[(int)Object::EnemyBullets] = bullets;
		objects[(int)Object::EnemyLasers] = lasers;
	}

	unsigned int Count(Object object) {
		return objects[(int)object];
	}

	void NotePlan(unsigned int count) { totals.planned += count; }
	void NoteCompleted() { ++totals.completed; }
	unsigned long long Completed() { return totals.completed; }
	void NoteLate(unsigned int count) { totals.late += count; }

	void WriteTotals(FILE* file) {
		fprintf(file, "extra draws: planned %llu, completed %llu, skipped by deadline %llu\n",
			totals.planned, totals.completed, totals.late);
	}
}
