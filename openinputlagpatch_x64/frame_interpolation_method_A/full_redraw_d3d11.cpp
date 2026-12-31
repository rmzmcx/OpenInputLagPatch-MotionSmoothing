#include "full_redraw.h"
#include "game_specific.h"
#include "frame_interpolation/interpolation_manager.h"

namespace FullRedraw {
namespace {
struct Layout {
	bool (*eligible)();
	bool (*begin)(DrawState&);
	bool (*prepare)();
	void (*project)(float);
	bool (*draw)();
	void (*end)(DrawState&);
};

const Layout th06c = {
	Th06c::interpolation_eligible, BeginC, Th06c::prepare_extra_draw,
	Th06c::project, DrawC, EndC
};
const Layout th06nc = {
	Th06nc::interpolation_eligible, BeginNC, nullptr,
	Th06nc::project, DrawNC, nullptr
};
const Layout* active;
}

void Select(X64Game game) {
	// The patch installer binds the version-specific RVAs before any draw.
	// Do not read or copy those addresses while selecting the pass.
	switch (game) {
	case X64Game::Th06cV103a:
	case X64Game::Th06cV103b:
		active = &th06c;
		break;
	case X64Game::Th06ncV107a:
	case X64Game::Th06ncV107b:
	case X64Game::Th06ncV108:
	case X64Game::Th06ncV109:
		active = &th06nc;
		break;
	default:
		active = nullptr;
	}
}

unsigned int Present11(LARGE_INTEGER base) {
	if (!active)
		return 0;
	const Layout& pass = *active;
	auto batch = FrameInterpolation::Begin(pass.eligible(), base);
	if (!batch.count || !FrameInterpolation::CanSaveSnapshot(batch))
		return batch.count;

	DrawState state = {};
	if (!pass.begin(state))
		return 0;
	FrameInterpolation::Run(batch, [&pass](float t) {
		if (pass.prepare && !pass.prepare())
			return false;
		pass.project(t);
		return pass.draw();
	});
	if (pass.end) {
		LARGE_INTEGER started;
		QueryPerformanceCounter(&started);
		pass.end(state);
		batch.budget->Restored(started);
	}
	// Diagnostics distinguish scheduled extras from completed screen flips.
	return batch.count;
}
}
