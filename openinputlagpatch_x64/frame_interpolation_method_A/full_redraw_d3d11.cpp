#include "full_redraw.h"
#include "game_specific.h"
#include "frame_interpolation/presentation_schedule.h"

namespace FullRedraw {
namespace {
struct Layout {
	bool (*eligible)();
	bool (*begin)(DrawState&);
	bool (*prepare)();
	void (*project)(float);
	bool (*draw)();
	void (*end)(DrawState&);
	bool check_before_snapshot;
};

const Layout th06c = {
	Th06c::interpolation_eligible, BeginC, Th06c::prepare_extra_draw,
	Th06c::project, DrawC, EndC, true
};
const Layout th06nc = {
	Th06nc::interpolation_eligible, BeginNC, nullptr,
	Th06nc::project, DrawNC, nullptr, false
};
const Layout* active;
FrameInterpolation::Schedule schedule;
}

void Select(X64Game game) {
	// The patch installer binds the version-specific RVAs before any draw.
	// Do not read or copy those addresses while selecting the pass.
	switch (game) {
	case X64Game::Th06c:
		active = &th06c;
		break;
	case X64Game::Th06ncV107a:
	case X64Game::Th06ncV107b:
	case X64Game::Th06ncV108:
		active = &th06nc;
		break;
	default:
		active = nullptr;
	}
}

double Phase() {
	return schedule.phase;
}

void ResetPhase() {
	schedule.phase = 0.0;
}

unsigned int Present11(LARGE_INTEGER base) {
	if (!active)
		return 0;
	const Layout& pass = *active;
	FrameInterpolation::Batch batch = {};
	batch.count = schedule.Plan(pass.eligible() ? Limiter::PresentRate() : 0,
		Limiter::game_fps, batch.spacing);
	if (!batch.count)
		return 0;

	const LONGLONG start = Limiter::FrameStart().QuadPart;
	const LONGLONG work = base.QuadPart - start;
	batch.base = base;
	batch.latest_start = FrameInterpolation::LatestStart(start, work);
	if (pass.check_before_snapshot) {
		// th06c can skip the full snapshot when even the first extra is too late.
		if (!start || work < 0)
			return 0;
		if (!work)
			batch.latest_start = start + Limiter::FrameWait().QuadPart;
		if (base.QuadPart + batch.spacing.QuadPart > batch.latest_start)
			return 0;
	}

	DrawState state = {};
	if (!pass.begin(state))
		return 0;
	float t;
	while (batch.Next(t)) {
		if (pass.prepare && !pass.prepare())
			break;
		pass.project(t);
		if (!pass.draw())
			break;
	}
	if (pass.end)
		pass.end(state);
	// Diagnostics distinguish scheduled extras from completed screen flips.
	return batch.count;
}
}
