#include "interpolation_diag.h"

namespace InterpolationDiag {
	// One game runs in a process. The standard frame history is shared across
	// titles. TH10 and TH095 have larger records with game-specific samples.
	static constexpr unsigned int Capacity = 300;
	static Frame history[Capacity];
	static unsigned int recorded;
	static unsigned int requested_total;
	static unsigned int dropped_total;

	void Record(const Frame& frame) {
		history[recorded++ % Capacity] = frame;
	}

	unsigned int FramesRecorded() { return recorded; }
	unsigned int HistorySize() { return recorded < Capacity ? recorded : Capacity; }

	const Frame& HistoryFrame(unsigned int index) {
		return history[(recorded - HistorySize() + index) % Capacity];
	}

	void NoteExtras(unsigned int requested, unsigned int dropped) {
		requested_total += requested;
		dropped_total += dropped;
	}

	unsigned int ExtrasAsked() { return requested_total; }
	unsigned int ExtrasDropped() { return dropped_total; }
}
