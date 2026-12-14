#pragma once

#include "frame_interpolation_method_A/full_redraw.h"

#include <Windows.h>
#include <d3d9.h>
#include "frame_interpolation_method_A/extra_state.h"

DWORD th19_rebase(DWORD address);
extern void** th19_sprite_manager;
void th19_player_check_draw_cache();
extern unsigned int th19_text_records_after;
extern ExtraTextState th19_text;
IDirect3DDevice9* th19_device();
void th19_anm_mark_layers_dirty();
void th19_project(float t);
void th19_restore_positions();

int __fastcall th19_fade_create_extra_guard(int a1, int a2, int a3, int a4, int a5, int a6, int a7);
