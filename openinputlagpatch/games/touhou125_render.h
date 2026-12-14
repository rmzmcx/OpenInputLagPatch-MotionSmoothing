#pragma once

#include "frame_interpolation_method_A/full_redraw.h"

#include <stdio.h>
#include <Windows.h>
#include <d3d9.h>

IDirect3DDevice9* th125_device();
extern bool th125_frame_ready;
extern unsigned int th125_render_calls;
extern unsigned int th125_extra_presentations;
void th125_player_measure();
void th125_lasers_measure();
void th125_project(float t);
void th125_restore_positions();
void th125_draw_diagnostics(FILE* file);
void th125_capture_live_frame();

void __fastcall th125_remove_draw_task_extra_guard(void* manager, void* task);
void th125_release_background_surface();
void* __stdcall th125_fade_create_extra_guard( int mode, int duration, int a3, int a4, int a5);
namespace Th125FullRedraw {
	void Render();
}
