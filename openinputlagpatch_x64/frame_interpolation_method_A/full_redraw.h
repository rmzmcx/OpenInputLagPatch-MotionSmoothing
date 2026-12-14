#pragma once

#include "x64_games.h"

namespace FullRedraw {
	void Select(X64Game game);
	unsigned int Present11(LARGE_INTEGER base);
	double Phase();
	void ResetPhase();
}
