#pragma once

#include "frame_interpolation_method_A/full_redraw.h"

extern unsigned int th9_diag_draw_calls;
extern unsigned int th9_d3d_state_failures;
extern bool th9_drew_frame;
extern bool th9_interpolation_installed;
extern bool th9_in_extra_draw;
unsigned char* th9_player(int side);
unsigned char* th9_bullet_manager(int side);
unsigned char* th9_bgscroll(int side);
void* th9_bgscroll_data(int side);
void th9_advance_objects(float t);
void th9_undo_objects();

namespace Th9FullRedraw {
	bool Ready();
	int __fastcall Render(void* chain);
}
