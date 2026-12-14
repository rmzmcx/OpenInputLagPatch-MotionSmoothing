#pragma once

#include "frame_interpolation_method_A/full_redraw.h"

#include <Windows.h>
#include "d3d8/d3d8.h"

extern unsigned char* th95_game_window;
extern void** th95_anm_manager;
IDirect3DDevice8* th95_device();
extern bool th95_in_extra_draw;
extern bool th95_drew_frame;
extern unsigned int th95_thprac_redraws;
extern unsigned int th95_thprac_get_draw_signature_mismatches;
extern unsigned int th95_thprac_dx8_signature_mismatches;
extern unsigned int th95_thprac_dx9_signature_mismatches;
extern unsigned int th95_thprac_device_null;
extern unsigned int th95_thprac_draw_data_null;
void th95_bullets_measure();
void th95_lasers_measure();
void th95_player_measure();
bool th95_has_interpolated_objects();
unsigned char* th95_find_thprac_module();
void th95_project(float t, bool interpolatePlayerBody, bool interpolateBulletsAndLasers);
void th95_restore_positions(bool interpolatePlayerBody, bool interpolateBulletsAndLasers);

namespace Th95FullRedraw {
	int __fastcall Render(void* chain);
}
