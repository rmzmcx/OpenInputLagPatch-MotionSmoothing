#pragma once

#include <Windows.h>

namespace X64Config {
extern UINT ReplayFastRate;
	UINT EffectiveReplayFastRate();
extern UINT ReplaySlowDiv;
extern BOOL ForceFlipDiscard;
extern BOOL AllowTearing;
extern int Interpolation;
extern UINT InterpolationFPS;
extern BOOL InterpolateBulletsAndLasers;
extern BOOL InterpolatePlayerBody;
extern BOOL InterpolatePlayerShots;
}
