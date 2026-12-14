#pragma once

#include "frame_interpolation_method_A/full_redraw.h"

#include <Windows.h>
#include "d3d8/d3d8.h"

IDirect3DDevice8* th8_device();
extern bool th8_drew_frame;
extern float th8_extra_t;
void th8_player_measure();
void th8_lasers_measure();
void th8_familiars_measure();
void th8_shots_measure();
void th8_project(float t, bool interpolateBulletsAndLasers, bool interpolatePlayerBody, bool interpolatePlayerShots);
void th8_restore_positions(bool interpolateBulletsAndLasers, bool interpolatePlayerBody, bool interpolatePlayerShots);

namespace Th8FullRedraw {
	void __fastcall Render(void* chain);
}
