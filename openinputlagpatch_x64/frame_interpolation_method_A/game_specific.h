#pragma once

#include "games/touhou6c_render.h"
#include "games/touhou6nc_render.h"

namespace FullRedraw {
	// th06c restores the original draw once after the batch. th06nc keeps
	// a version-sized logic snapshot and restores changes after each pass.
	struct DrawState {
		uint8_t normal_draw[Th06c::kDrawStateSize];
	};

	bool BeginC(DrawState& state);
	bool DrawC();
	void EndC(DrawState& state);
	bool BeginNC(DrawState& state);
	bool DrawNC();
}
