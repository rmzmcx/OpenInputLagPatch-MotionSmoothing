#pragma once

#include "frame_interpolation_method_A/full_redraw.h"

#include <Windows.h>
#include <d3d9.h>

DWORD th20_rebase(DWORD address);
extern void (__fastcall* th20_render_objects)(void*);
extern void** th20_sprite_manager;
extern void* th20_renderer;
IDirect3DDevice9* th20_device();
void th20_anm_mark_layers_dirty();
extern void* th20_text_object;
extern const size_t th20_text_record_count;
extern unsigned int th20_text_records;
extern unsigned int th20_text_records_after;
unsigned int th20_text_count();
bool th20_readable(const void* pointer, size_t size);
void th20_project(float t);
void th20_restore_positions();

void __cdecl th20_fade_create_extra_guard(int mode, int duration, int a3, int a4, int a5, int a6);
namespace Th20FullRedraw {
	void __fastcall Render(void* scene);
}
