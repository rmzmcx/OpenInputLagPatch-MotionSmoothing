#pragma once

#include "frame_interpolation_method_A/full_redraw.h"

#include <Windows.h>
#include <d3d9.h>

extern void* const th10_sprite_manager;
IDirect3DDevice9* th10_device();
extern void** const th10_fps;
void th10_project(float t);
void th10_restore_positions();

void th10_fps_save();
void* __stdcall th10_fade_create_extra_guard(int mode, int duration, int a3, int a4, int a5);
namespace Th10FullRedraw {
	int __stdcall Render(void* scene);
}
