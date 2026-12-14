#pragma once

#include <Windows.h>
#include <stdint.h>

namespace Th06c {
constexpr uintptr_t kDrawTaskRootRva = 0x3EC5B0;
constexpr uintptr_t kFadeDrawCallbackRva = 0x18AA0;
constexpr uintptr_t kStageTransitionDrawCallbackRva = 0x24100;
constexpr uintptr_t kAsciiManagerRva = 0x9552D0;
constexpr size_t kTransitionProgress = 1980;
constexpr size_t kDrawStateSize = 64;
extern uintptr_t game_base;
extern bool extra_render_active;
extern uint32_t extra_presentations_total;
void* draw_task_context(uintptr_t callback_rva);
bool interpolation_eligible();
bool save_normal_draw(uint8_t* normal_draw_state);
bool prepare_extra_draw();
void project(float t);
void forget_anm_cache();
void compose_and_present();
void restore_normal_draw(uint8_t* normal_draw_state);
}
