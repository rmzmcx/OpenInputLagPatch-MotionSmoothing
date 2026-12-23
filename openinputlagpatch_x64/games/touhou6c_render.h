#pragma once

#include <Windows.h>
#include <stdint.h>

namespace Th06c {
struct RenderRvas {
	uintptr_t draw_task_root;
	uintptr_t fade_draw_callback;
	uintptr_t stage_transition_draw_callback;
	uintptr_t ascii_manager;
	uintptr_t game_draw_callback;
	uintptr_t flush_text;
};
const RenderRvas& render_rvas();

constexpr size_t kTransitionProgress = 1980;
constexpr size_t kDrawStateSize = 64;
extern uintptr_t game_base;
extern bool extra_render_active;
void* draw_task_context(uintptr_t callback_rva);
bool interpolation_eligible();
bool save_normal_draw(uint8_t* normal_draw_state);
bool prepare_extra_draw();
void project(float t);
void forget_anm_cache();
void compose_and_present();
void restore_normal_draw(uint8_t* normal_draw_state);
}
