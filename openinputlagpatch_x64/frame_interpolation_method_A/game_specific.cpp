#include "game_specific.h"
#include "d3d11_hook.h"
#include <stdio.h>
#include <string.h>

namespace Th06c {

constexpr uintptr_t kGameDrawCallbackRva = 0x366D0;
constexpr uintptr_t kAsciiTextCount = 0x32B9C;
constexpr uintptr_t kAsciiTextData = 0x22C3C;
constexpr uintptr_t kAsciiTextStride = 0x32BA0;
constexpr uintptr_t kFlushTextRva = 0x62330;
constexpr size_t kFadeDrawStateSize = 0x40;
using DrawTaskFunction = int64_t(__fastcall*)(void*);
using FlushTextFunction = int64_t(__fastcall*)(void*, int, int, int, int);

static void flush_draw_text() {
	uint8_t* ascii = *(uint8_t**)(game_base + kAsciiManagerRva);
	if (ascii == nullptr)
		return;
	const int count = *(int*)(ascii + kAsciiTextCount);
	if (count <= 0)
		return;
	((FlushTextFunction)(game_base + kFlushTextRva))(
		ascii + kAsciiTextData, count, 4,
		*(int*)(ascii + kAsciiTextStride), 1);
	*(int*)(ascii + kAsciiTextCount) = 0;
}

static bool render_draw_tasks() {
	const uintptr_t game_draw_callback =
		game_base + kGameDrawCallbackRva;
	uint8_t* task = (uint8_t*)(game_base + kDrawTaskRootRva);
	while (task != nullptr) {
		DrawTaskFunction callback =
			*(DrawTaskFunction*)(task + 0x08);
		uint8_t* next = *(uint8_t**)(task + 0x28);
		if (callback != nullptr) {
			void* context = *(void**)(task + 0x38);
			int* fade = nullptr;
			int fade_after = 0;
			uint8_t fade_draw_state[kFadeDrawStateSize] = {};
			bool have_fade_draw_state = false;
			uint8_t transition_state = 0;
			bool have_transition_state = false;
			if ((uintptr_t)callback == game_draw_callback) {
				fade = (int*)context;
				fade_after = fade[0];
				const int target = fade[17792];
				const int before = target != 0
					? (fade_after > 0 ? fade_after - 1 : 0)
					: (fade_after != 0 ? fade_after + 1 : 0);
				fade[0] = before;
			}
			if ((uintptr_t)callback ==
				game_base + kFadeDrawCallbackRva) {
				memcpy(fade_draw_state, context, kFadeDrawStateSize);
				have_fade_draw_state = true;
			}
			if ((uintptr_t)callback ==
				game_base + kStageTransitionDrawCallbackRva) {
				transition_state = *((uint8_t*)context + kTransitionProgress);
				have_transition_state = true;
			}
			int64_t result = 0;
			do {
				result = callback(context);
				if ((fade || have_fade_draw_state || have_transition_state) &&
					draw_task_context((uintptr_t)callback - game_base) != context)
					return false;
			} while (result == 2);
			flush_draw_text();
			if (fade != nullptr)
				fade[0] = fade_after;
			if (have_fade_draw_state)
				memcpy(context, fade_draw_state, kFadeDrawStateSize);
			if (have_transition_state)
				*((uint8_t*)context + kTransitionProgress) = transition_state;
			if (result >= 3 && result <= 5)
				return false;
		}
		task = next;
	}
	return true;
}
}

namespace Th06nc {

static uint8_t* logic_state_snapshot;
static uint64_t logic_state_snapshot_hash;

bool HasSnapshot() {
	return logic_state_snapshot != nullptr;
}

struct NativeFpsState {
	int32_t counter;
	int64_t window_start;
	float lost_fast;
	float lost_slow;
	char text[256];
};

static uint64_t hash_bytes(uint64_t hash, const void* data, size_t size) {
	const uint8_t* bytes = (const uint8_t*)data;
	while (size >= sizeof(uint64_t)) {
		uint64_t word = 0;
		memcpy(&word, bytes, sizeof(word));
		hash ^= word;
		hash *= 1099511628211ull;
		hash ^= hash >> 32;
		bytes += sizeof(word);
		size -= sizeof(word);
	}
	while (size-- != 0) {
		hash ^= *bytes++;
		hash *= 1099511628211ull;
	}
	return hash;
}

static uint64_t hash_logic_state() {
	uint64_t hash = 1469598103934665603ull;
	for (const auto& region : kLogicStateRegions) {
		hash = hash_bytes(hash, game_address(region[0]), region[1]);
	}
	return hash;
}

static bool ensure_logic_state_snapshot() {
	if (logic_state_snapshot != nullptr)
		return true;
	logic_state_snapshot = (uint8_t*)VirtualAlloc(nullptr, kLogicStateSize,
		MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
	return logic_state_snapshot != nullptr;
}

static void save_logic_state_snapshot() {
	size_t offset = 0;
	for (const auto& region : kLogicStateRegions) {
		memcpy(logic_state_snapshot + offset, game_address(region[0]),
			region[1]);
		offset += region[1];
	}
	logic_state_snapshot_hash = hash_bytes(1469598103934665603ull,
		logic_state_snapshot, kLogicStateSize);
}

static void restore_logic_state_if_changed() {
	if (logic_state_snapshot == nullptr)
		return;
	const uint64_t current_hash = hash_logic_state();
	if (current_hash == logic_state_snapshot_hash)
		return;

	size_t offset = 0;
	for (const auto& region : kLogicStateRegions) {
		memcpy(game_address(region[0]), logic_state_snapshot + offset,
			region[1]);
		offset += region[1];
	}
	++current_frame_state_restores;
}

static void save_native_fps_state(NativeFpsState* state) {
	if (kNativeFpsCounterRva == 0 || kNativeFpsWindowStartRva == 0 ||
		kNativeFpsLostFastRva == 0 || kNativeFpsLostSlowRva == 0 ||
		kNativeFpsTextRva == 0) {
		return;
	}
	state->counter =
		*(const int32_t*)game_address(kNativeFpsCounterRva);
	state->window_start =
		*(const int64_t*)game_address(kNativeFpsWindowStartRva);
	state->lost_fast =
		*(const float*)game_address(kNativeFpsLostFastRva);
	state->lost_slow =
		*(const float*)game_address(kNativeFpsLostSlowRva);
	memcpy(state->text, game_address(kNativeFpsTextRva),
		sizeof(state->text));
}

static void restore_native_fps_state(const NativeFpsState* state) {
	if (kNativeFpsCounterRva == 0 || kNativeFpsWindowStartRva == 0 ||
		kNativeFpsLostFastRva == 0 || kNativeFpsLostSlowRva == 0 ||
		kNativeFpsTextRva == 0) {
		return;
	}
	*(int32_t*)game_address(kNativeFpsCounterRva) = state->counter;
	*(int64_t*)game_address(kNativeFpsWindowStartRva) =
		state->window_start;
	*(float*)game_address(kNativeFpsLostFastRva) = state->lost_fast;
	*(float*)game_address(kNativeFpsLostSlowRva) = state->lost_slow;
	memcpy(game_address(kNativeFpsTextRva), state->text,
		sizeof(state->text));
}
}

namespace FullRedraw {
bool BeginC(DrawState& state) {
	return Th06c::save_normal_draw(state.normal_draw);
}

bool DrawC() {
	using namespace Th06c;
	forget_anm_cache();
	d3d11_clear_current_depth();
	extra_render_active = true;
	const bool complete = render_draw_tasks();
	if (complete)
		compose_and_present();
	extra_render_active = false;
	if (complete)
		++extra_presentations_total;
	return complete;
}

void EndC(DrawState& state) {
	Th06c::restore_normal_draw(state.normal_draw);
}

bool BeginNC(DrawState&) {
	using namespace Th06nc;
	if (!ensure_logic_state_snapshot()) {
		printf("TH06NC: logic-state snapshot allocation failed\n");
		return false;
	}
	save_logic_state_snapshot();
	return true;
}

bool DrawNC() {
	using namespace Th06nc;
	// Only the game draw sees the projected objects. Composition and thprac
	// use the original positions, then the logic snapshot repairs draw writes.
	extra_render_active = true;
	render_chain();
	extra_render_active = false;
	restore_positions();
	prepare_thprac_for_extra_presentation();

	NativeFpsState native_fps;
	save_native_fps_state(&native_fps);
	extra_presentation_active = true;
	frame_compose_original();
	extra_presentation_active = false;
	restore_native_fps_state(&native_fps);
	restore_logic_state_if_changed();
	++interpolation_extra_count;
	return true;
}
}
