#pragma once

#include "frame_interpolation_method_A/full_redraw.h"

#include <Windows.h>
#include <d3d9.h>

IDirect3DDevice9* th13_device();
void th13_project(float t);
void th13_restore_positions();

void* __cdecl th13_fade_alloc_guard(size_t size);
