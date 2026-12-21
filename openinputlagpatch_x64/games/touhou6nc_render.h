#pragma once

#include <Windows.h>
#include <stdint.h>
#include "frame_interpolation_method_A/extra_state.h"

namespace Th06nc {
using FrameComposeFunction = uintptr_t(__fastcall*)();
extern uintptr_t kNativeFpsTextRva;
extern uintptr_t kNativeFpsCounterRva;
extern uintptr_t kNativeFpsWindowStartRva;
extern uintptr_t kNativeFpsLostFastRva;
extern uintptr_t kNativeFpsLostSlowRva;
extern uintptr_t game_base;
extern FullRedraw::SnapshotRegion kLogicStateRegions[10];
extern uint32_t current_frame_state_restores;
extern bool extra_presentation_active;
extern bool extra_render_active;
extern FrameComposeFunction frame_compose_original;
uint8_t* game_address(uintptr_t rva);
bool interpolation_eligible();
void project(float t);
void render_chain();
void restore_positions();
void prepare_thprac_for_extra_presentation();
bool HasSnapshot();
}
