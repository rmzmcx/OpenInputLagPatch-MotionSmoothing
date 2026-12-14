#pragma once

#include "frame_interpolation_method_A/full_redraw.h"

#include "frame_interpolation_method_A/extra_state.h"

extern int (*th143_render_objects)();
extern void** const th143_sprite_manager;
extern unsigned int th143_thprac_redraws;
extern unsigned int th143_thprac_module_misses;
extern unsigned int th143_thprac_signature_misses;
extern unsigned int th143_thprac_draw_data_misses;
extern ExtraTextState th143_text;
void th143_project(float t);
void th143_restore_positions();

namespace Th143FullRedraw {
	void Render();
}
