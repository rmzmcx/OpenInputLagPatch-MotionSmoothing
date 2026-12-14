#pragma once

#include "frame_interpolation_method_A/full_redraw.h"

#include <Windows.h>
#include <d3d9.h>

IDirect3DDevice9* th12_device();
void th12_project(float t);
void th12_restore_positions();

void* __stdcall th12_fade_create_extra_guard(int mode, int duration, int a3, int a4, int a5, int a6);
