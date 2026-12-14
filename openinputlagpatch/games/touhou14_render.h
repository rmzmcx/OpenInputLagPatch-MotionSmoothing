#pragma once

#include "frame_interpolation_method_A/full_redraw.h"

#include <Windows.h>

void th14_project(float t);
void th14_restore_positions();

void* __cdecl th14_fade_alloc_guard(size_t size);
