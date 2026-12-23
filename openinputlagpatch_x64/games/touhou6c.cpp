#include <Windows.h>
#include <intrin.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "common.h"
#include "config.h"
#include "d3d11_hook.h"
#include "imgui_overlay_x64.h"
#include "limiter.h"
#include "frame_interpolation_method_A/full_redraw.h"
#include "touhou6c_render.h"
#include "patch_util.h"
#include "frame_interpolation/interpolation_manager.h"
#include "frame_interpolation/player_interpolation.h"
#include "frame_interpolation/projectile_motion.h"
#include "frame_interpolation/sprite_motion.h"
#include "frame_interpolation_method_A/extra_state.h"
#include "x64_config.h"
#include "x64_games.h"
#include "touhou6c.h"
#ifdef OILP_UI_TEXT_EDITOR
#include "editor_input_x64.h"
#endif

namespace Th06c {

constexpr uintptr_t kAnmCurrentTexture = 0x1CB50;
constexpr uintptr_t kAnmBlendMode = 0x1CB54;
constexpr uintptr_t kAnmColorOp = 0x1CB55;
constexpr uintptr_t kAnmRenderMode = 0x1CB56;
constexpr uintptr_t kAnmFocusFlag = 0x1CB57;
constexpr uintptr_t kAnmCurrentSprite = 0x1CB58;

constexpr size_t kFadeManagerSize = 0x1178;
constexpr size_t kSceneMatricesSize = 0x80;
constexpr uintptr_t kBackgroundColorDirty = 0x9C;
constexpr uintptr_t kBackgroundVmCount = 0xA0;
constexpr uintptr_t kBackgroundVmPointer = 0x88;
constexpr size_t kBackgroundVmStride = 0x110;
// stage1.std alone contains 343 quads. The old 256 entry limit silently
// skipped the whole VM snapshot, leaving the extra pass with positions that
// the normal pass had already projected.
constexpr size_t kBackgroundVmMax = 1024;
constexpr size_t kStageTransitionStateSize = 0x7A0;

constexpr uintptr_t kBulletSlotsOffset = 0x08;
constexpr unsigned int kBulletCount = 640;
constexpr size_t kBulletSize = 0x5D0;
constexpr uintptr_t kBulletVelocity = 0x08;
constexpr uintptr_t kBulletPosition = 0x30;
constexpr uintptr_t kBulletState = 0x44;

constexpr unsigned int kLaserCount = 64;
constexpr size_t kLaserSize = 0x278;
constexpr uintptr_t kLaserWidth = 0x04;
constexpr uintptr_t kLaserStart = 0x10;
constexpr uintptr_t kLaserEnd = 0x14;
constexpr uintptr_t kLaserAngle = 0x240;
constexpr uintptr_t kLaserActive = 0x254;
constexpr uintptr_t kLaserPosition = 0x258;

constexpr uintptr_t kPlayerX = 0x7248;
constexpr uintptr_t kPlayerY = 0x724C;
constexpr uintptr_t kPlayerMoveMultiplierX = 0x7228;
constexpr uintptr_t kPlayerSpeed = 0x7380;
constexpr uintptr_t kPlayerOption0 = 0x73A0;
constexpr uintptr_t kPlayerOption1 = 0x73AC;
constexpr uintptr_t kPlayerState = 0x73B8;
constexpr uintptr_t kPlayerOptionsVisible = 0x7500;
constexpr uintptr_t kPlayerShots = 0x428;
constexpr unsigned int kPlayerShotCount = 80;
constexpr size_t kPlayerShotSize = 0x160;
constexpr uintptr_t kPlayerShotState = 0x10;
constexpr uintptr_t kPlayerShotType = 0x12;
constexpr uintptr_t kPlayerShotDrawPosition = 0xE0;
constexpr uintptr_t kPlayerShotLogicalPosition = 0x12C;
constexpr float kPlayerMaxStep = 48.0f;
constexpr float kPlayerShotMaxStep = 16.0f;
constexpr float kLaserMaxStep = 48.0f;
constexpr float kLaserMaxAngleStep = 0.7853981634f;

constexpr size_t kBulletStateRegionSize = 0xE8810;
constexpr size_t kLaserStateRegionSize = 0xF408;
constexpr size_t kEffectStateRegionSize = 0x31190;
constexpr size_t kEnemyStateRegionSize = 0xFF020;
constexpr size_t kPlayerStateRegionSize = 0x9C00;
constexpr size_t kBulletEffectStateRegionSize = 0x2A000;
constexpr size_t kGameManagerStateRegionSize = 0x11628;

using UpdateChainFunction = char(__fastcall*)(void*);
using MainLoopFunction = int64_t(__fastcall*)(int64_t);
using PresentThunkFunction = int64_t(__fastcall*)();
using ComposeFunction = int64_t(__fastcall*)(void*);

using ResetDrawStateFunction = void(__fastcall*)();
using SaveDrawStateFunction = int64_t(__fastcall*)(void*, char);
using RestoreDrawStateFunction = int64_t(__fastcall*)(void*);
using GetDrawScreenFunction = int(__fastcall*)();
using SetDrawScreenFunction = int64_t(__fastcall*)(int);
using SetMatrixFunction = int64_t(__fastcall*)(const void*);
using ClearDepthFunction = int64_t(__fastcall*)(void*);
using InputUpdateFunction = int(__fastcall*)();
using AudioPositionFunction = int64_t(__fastcall*)(int);
using AudioSampleRateFunction = int64_t(__fastcall*)(int);
using AudioLengthFunction = int64_t(__fastcall*)(int);
using AudioSeekFunction = int64_t(__fastcall*)(int64_t, int);
using CreateSwapChainForHwndFunction = HRESULT(__fastcall*)(
	IUnknown*, HWND, const DXGI_SWAP_CHAIN_DESC1*,
	const DXGI_SWAP_CHAIN_FULLSCREEN_DESC*,
	IDXGIOutput*, IDXGISwapChain1**);
using CreateSwapChainFunction = HRESULT(__fastcall*)(
	DXGI_SWAP_CHAIN_DESC*, IDXGISwapChain**);

uintptr_t game_base;
bool installed;
bool update_chain_hook_installed;
bool inline_limiter_patched;
bool main_loop_hook_installed;
bool present_call_hook_installed;
bool input_update_hook_installed;
bool swapchain_hook_installed;
bool legacy_swapchain_hook_installed;

UpdateChainFunction update_chain_original;
MainLoopFunction main_loop_original;
PresentThunkFunction present_thunk_original;
ComposeFunction compose_original;
GetDrawScreenFunction get_draw_screen_original;
SetDrawScreenFunction set_draw_screen_original;
InputUpdateFunction input_update_original;
CreateSwapChainForHwndFunction create_swapchain_original;
CreateSwapChainFunction legacy_create_swapchain_original;

bool extra_render_active;
uint32_t logic_updates_this_frame;
uint32_t current_frame_updates;
uint32_t swapchain_creation_path;
HRESULT swapchain_creation_result;

using FrameInterpolation::MeasuredStep;
using FrameInterpolation::PlayerShotMotion;
using FrameInterpolation::StepLimit;

struct LaserMotion {
	bool known;
	float step[6];
	float last[6];
};

unsigned int projected_bullet_count;
unsigned int projected_player_shot_count;

MeasuredStep player_step;
MeasuredStep option_step[2];
PlayerShotMotion player_shot_motion[kPlayerShotCount];

LaserMotion laser_motion[kLaserCount];
unsigned int projected_laser_count;
unsigned int laser_angle_jumps;

struct GameRvas {
	uintptr_t update_chain;
	uintptr_t present_thunk;
	uintptr_t present_call;
	uintptr_t main_loop_call;
	uintptr_t main_loop;
	uintptr_t inline_limiter;
	uintptr_t limiter_clock_slot;
	uintptr_t native_fps;
	uintptr_t replay_fast_limit;
	uintptr_t input_update_call;
	uintptr_t input_update;
	uintptr_t compose;
	uintptr_t create_swap_chain_for_hwnd;
	uintptr_t legacy_swap_chain;
	uintptr_t legacy_swap_chain_call;
	uintptr_t screen_change_mode;
	uintptr_t dw_user;
	uintptr_t ascii_text_cursor;
	uintptr_t reset_draw_state;
	uintptr_t save_draw_state;
	uintptr_t restore_draw_state;
	uintptr_t get_draw_screen;
	uintptr_t set_draw_screen;
	uintptr_t set_view_matrix;
	uintptr_t set_projection_matrix;
	uintptr_t clear_depth;
	uintptr_t draw_origin;
	uintptr_t draw_width;
	uintptr_t draw_height;
	uintptr_t draw_depth;
	uintptr_t scene_matrices;
	uintptr_t background_manager;
	uintptr_t game_manager_context;
	uintptr_t stage_transition_state;
	uintptr_t bullet_manager;
	uintptr_t laser_slots;
	uintptr_t player;
	uintptr_t input_state;
	uintptr_t replay_manager;
	uintptr_t input_history;
	uintptr_t controller_buttons;
	uintptr_t player_left_level;
	uintptr_t previous_input_state;
	uintptr_t game_mode;
	uintptr_t audio_stream;
	uintptr_t audio_active;
	uintptr_t audio_loop_flag;
	uintptr_t audio_loop_points;
	uintptr_t audio_position;
	uintptr_t audio_sample_rate;
	uintptr_t audio_length;
	uintptr_t audio_seek;
	uintptr_t replay_mode;
	uintptr_t replay_speed_blocked;
	uintptr_t replay_fast_blocked;
	uintptr_t update_blocked;
	uintptr_t renderer_backend;
	uintptr_t effect_state;
	uintptr_t enemy_state;
	uintptr_t bullet_effect_state;
	RenderRvas render;

	// Slow playback needs only the regions mutated during drawing. Extra
	// presentations also project bullets, lasers and the player.
	FullRedraw::SnapshotRegion draw_regions[4] = {
		{ bullet_effect_state, kBulletEffectStateRegionSize },
		{ effect_state, kEffectStateRegionSize },
		{ enemy_state, kEnemyStateRegionSize },
		{ game_manager_context, kGameManagerStateRegionSize },
	};
	FullRedraw::SnapshotRegion motion_regions[3] = {
		{ bullet_manager, kBulletStateRegionSize },
		{ laser_slots, kLaserStateRegionSize },
		{ player, kPlayerStateRegionSize },
	};
};

constexpr GameRvas kV103a = {
	0x0256B0, // update_chain
	0x0755C0, // present_thunk
	0x025B0B, // present_call
	0x02C627, // main_loop_call
	0x0258A0, // main_loop
	0x025B10, // inline_limiter
	0xBC2A80, // limiter_clock_slot
	0x025C61, // native_fps
	0x025957, // replay_fast_limit
	0x0583C4, // input_update_call
	0x00FA80, // input_update
	0x0592D0, // compose
	0x252200, // create_swap_chain_for_hwnd
	0x252530, // legacy_swap_chain
	0x234EBD, // legacy_swap_chain_call
	0x072180, // screen_change_mode
	0xBC2580, // dw_user
	0x3E64A0, // ascii_text_cursor
	0x0591D0, // reset_draw_state
	0x055730, // save_draw_state
	0x055830, // restore_draw_state
	0x063A60, // get_draw_screen
	0x076220, // set_draw_screen
	0x077750, // set_view_matrix
	0x0775F0, // set_projection_matrix
	0x05F380, // clear_depth
	0xBC28FC, // draw_origin
	0xBC2904, // draw_width
	0xBC2908, // draw_height
	0xBC2910, // draw_depth
	0xBC2828, // scene_matrices
	0x3EEF30, // background_manager
	0xBA73C0, // game_manager_context
	0x3ED010, // stage_transition_state
	0x955410, // bullet_manager
	0xA3DC28, // laser_slots
	0xBB89F0, // player
	0x955390, // input_state
	0x955380, // replay_manager
	0x9552D8, // input_history
	0xA7E1DC, // controller_buttons
	0x3EE7F4, // player_left_level
	0x955394, // previous_input_state
	0xBC28AC, // game_mode
	0x3EEA3C, // audio_stream
	0x3EEA4C, // audio_active
	0x3EEA4D, // audio_loop_flag
	0x3EEA50, // audio_loop_points
	0x0A4600, // audio_position
	0x0A4700, // audio_sample_rate
	0x0A4CE0, // audio_length
	0x0A9660, // audio_seek
	0x3ED7B8, // replay_mode
	0x3ED7D1, // replay_speed_blocked
	0x3ED7CC, // replay_fast_blocked
	0x3ED7D2, // update_blocked
	0x7E370C, // renderer_backend
	0xA4D030, // effect_state
	0xA7E1E0, // enemy_state
	0xB7D368, // bullet_effect_state
	{
		0x3EC5B0, // draw_task_root
		0x018AA0, // fade_draw_callback
		0x024100, // stage_transition_draw_callback
		0x9552D0, // ascii_manager
		0x0366D0, // game_draw_callback
		0x062330, // flush_text
	},
};

constexpr GameRvas kV103b = {
	0x0256B0, // update_chain
	0x075550, // present_thunk
	0x025B0B, // present_call
	0x02C5C7, // main_loop_call
	0x0258A0, // main_loop
	0x025B10, // inline_limiter
	0xBC2A70, // limiter_clock_slot
	0x025C61, // native_fps
	0x025957, // replay_fast_limit
	0x058384, // input_update_call
	0x00FA80, // input_update
	0x059290, // compose
	0x252190, // create_swap_chain_for_hwnd
	0x2524C0, // legacy_swap_chain
	0x234E4D, // legacy_swap_chain_call
	0x072110, // screen_change_mode
	0xBC2570, // dw_user
	0x3E64A0, // ascii_text_cursor
	0x059190, // reset_draw_state
	0x0556F0, // save_draw_state
	0x0557F0, // restore_draw_state
	0x0639F0, // get_draw_screen
	0x0761B0, // set_draw_screen
	0x0776E0, // set_view_matrix
	0x077580, // set_projection_matrix
	0x05F310, // clear_depth
	0xBC28EC, // draw_origin
	0xBC28F4, // draw_width
	0xBC28F8, // draw_height
	0xBC2900, // draw_depth
	0xBC2818, // scene_matrices
	0x3EEF30, // background_manager
	0xBA73B0, // game_manager_context
	0x3ED010, // stage_transition_state
	0x955400, // bullet_manager
	0xA3DC18, // laser_slots
	0xBB89E0, // player
	0x955380, // input_state
	0x955370, // replay_manager
	0x9552C8, // input_history
	0xA7E1CC, // controller_buttons
	0x3EE7F4, // player_left_level
	0x955384, // previous_input_state
	0xBC289C, // game_mode
	0x3EEA3C, // audio_stream
	0x3EEA4C, // audio_active
	0x3EEA4D, // audio_loop_flag
	0x3EEA50, // audio_loop_points
	0x0A4590, // audio_position
	0x0A4690, // audio_sample_rate
	0x0A4C70, // audio_length
	0x0A95F0, // audio_seek
	0x3ED7B8, // replay_mode
	0x3ED7D1, // replay_speed_blocked
	0x3ED7CC, // replay_fast_blocked
	0x3ED7D2, // update_blocked
	0x7E36FC, // renderer_backend
	0xA4D020, // effect_state
	0xA7E1D0, // enemy_state
	0xB7D358, // bullet_effect_state
	{
		0x3EC5B0, // draw_task_root
		0x018AA0, // fade_draw_callback
		0x024100, // stage_transition_draw_callback
		0x9552C0, // ascii_manager
		0x036690, // game_draw_callback
		0x0622C0, // flush_text
	},
};

static const GameRvas* rvas;

const RenderRvas& render_rvas() {
	return rvas->render;
}

struct Snapshot {
	FullRedraw::RegionSnapshot draw;
	FullRedraw::RegionSnapshot motion;
};
Snapshot logic_snapshot;
Snapshot post_draw_snapshot;
bool full_snapshot_valid;
uint8_t frame_draw_state[kDrawStateSize];
bool frame_draw_state_valid;

struct SceneState {
	uint64_t draw_origin;
	uint32_t draw_width;
	uint64_t draw_height;
	uint32_t draw_depth;
	int draw_screen;
	uint32_t text_cursor;
	uint8_t matrices[kSceneMatricesSize];
	uint32_t background_color_dirty;
	uint32_t background_vm_count;
	void* transition_context;
	uint8_t transition_progress;
	void* fade_context;
	uint8_t fade[kFadeManagerSize];
	void* background_vm_pointer;
	size_t background_vm_size;
	uint8_t background_vms[kBackgroundVmMax * kBackgroundVmStride];
	uint8_t transition[kStageTransitionStateSize];
	bool valid;
};

SceneState scene_state;
uint32_t physical_input_state;

bool diag_key_down;
uint32_t frame_number;
bool replay_fast_was_active;
unsigned int replay_slow_skip_counter;
bool replay_slow_active;
int replay_slow_stream = -1;
int64_t replay_slow_bgm_start = -1;
uint64_t replay_slow_frames;
uint64_t replay_slow_ticks;
double replay_slow_debt;

void apply_replay_fast_rate();
bool replay_slow_requested();

bool transition_draw_active();

void clear_game_depth() {
	if (game_base == 0)
		return;
	((ClearDepthFunction)(game_base + rvas->clear_depth))(nullptr);
}

void apply_scene_matrices(const uint8_t* matrices) {
	if (game_base == 0 || matrices == nullptr)
		return;
	((SetMatrixFunction)(game_base + rvas->set_view_matrix))(matrices);
	((SetMatrixFunction)(game_base + rvas->set_projection_matrix))(
		matrices + 0x40);
}

bool hook_matches(uintptr_t rva, const uint8_t* expected, size_t size) {
	return game_base != 0 &&
		memcmp((const void*)(game_base + rva), expected, size) == 0;
}

void advance_bullets(float t) {
	projected_bullet_count = 0;
	uint8_t* manager = (uint8_t*)(game_base + rvas->bullet_manager);
	for (unsigned int i = 0; i < kBulletCount; ++i) {
		uint8_t* slot = manager + kBulletSlotsOffset +
			(size_t)i * kBulletSize;
		const uint16_t state = *(const uint16_t*)(slot + kBulletState);
		const float scale = FrameInterpolation::BulletScale(state, 0.0f);
		if (scale == 0.0f)
			continue;
		++projected_bullet_count;
		float* position = (float*)(slot + kBulletPosition);
		const float* velocity = (const float*)(slot + kBulletVelocity);
		FrameInterpolation::AdvanceBullet(position, velocity, scale, t);
	}
}

void read_laser_fields(uint8_t* slot, float values[6]) {
	values[0] = *(const float*)(slot + kLaserPosition);
	values[1] = *(const float*)(slot + kLaserPosition + 4);
	values[2] = *(const float*)(slot + kLaserAngle);
	values[3] = *(const float*)(slot + kLaserStart);
	values[4] = *(const float*)(slot + kLaserEnd);
	values[5] = *(const float*)(slot + kLaserWidth);
}

void write_laser_fields(uint8_t* slot, const float values[6]) {
	*(float*)(slot + kLaserPosition) = values[0];
	*(float*)(slot + kLaserPosition + 4) = values[1];
	*(float*)(slot + kLaserAngle) = values[2];
	*(float*)(slot + kLaserStart) = values[3];
	*(float*)(slot + kLaserEnd) = values[4];
	*(float*)(slot + kLaserWidth) = values[5];
}

void measure_lasers() {
	laser_angle_jumps = 0;
	uint8_t* slots = (uint8_t*)(game_base + rvas->laser_slots);
	for (unsigned int i = 0; i < kLaserCount; ++i) {
		uint8_t* slot = slots + (size_t)i * kLaserSize;
		LaserMotion& motion = laser_motion[i];
		if (*(const uint8_t*)(slot + kLaserActive) == 0) {
			motion.known = false;
			continue;
		}
		float values[6];
		read_laser_fields(slot, values);
		if (motion.known) {
			float step[6];
			for (unsigned int field = 0; field < 6; ++field)
				step[field] = values[field] - motion.last[field];
			step[2] = FrameInterpolation::WrapAngleStep(step[2]);
			if (fabsf(step[0]) > kLaserMaxStep ||
				fabsf(step[1]) > kLaserMaxStep ||
				fabsf(step[2]) > kLaserMaxAngleStep)
				memset(step, 0, sizeof(step));
			if (step[2] != 0.0f)
				++laser_angle_jumps;
			memcpy(motion.step, step, sizeof(step));
		} else {
			memset(motion.step, 0, sizeof(motion.step));
			motion.known = true;
		}
		memcpy(motion.last, values, sizeof(values));
	}
}

void advance_lasers(float t) {
	projected_laser_count = 0;
	uint8_t* slots = (uint8_t*)(game_base + rvas->laser_slots);
	for (unsigned int i = 0; i < kLaserCount; ++i) {
		uint8_t* slot = slots + (size_t)i * kLaserSize;
		if (*(const uint8_t*)(slot + kLaserActive) == 0 ||
			!laser_motion[i].known)
			continue;
		float values[6];
		read_laser_fields(slot, values);
		for (unsigned int field = 0; field < 6; ++field)
			values[field] += laser_motion[i].step[field] * t;
		write_laser_fields(slot, values);
		++projected_laser_count;
	}
}

void measure_player_and_shots() {
	uint8_t* player = (uint8_t*)(game_base + rvas->player);
	const float player_x = *(const float*)(player + kPlayerX);
	const float player_y = *(const float*)(player + kPlayerY);
	player_step.Measure(player_x, player_y, kPlayerMaxStep, StepLimit::Axis);

	for (unsigned int option = 0; option < 2; ++option) {
		const uintptr_t offset = option == 0
			? kPlayerOption0 : kPlayerOption1;
		const float x = *(const float*)(player + offset);
		const float y = *(const float*)(player + offset + 4);
		option_step[option].Measure(x, y, kPlayerMaxStep, StepLimit::Axis);
	}

	uint8_t* shots = player + kPlayerShots;
	for (unsigned int i = 0; i < kPlayerShotCount; ++i) {
		uint8_t* shot = shots + (size_t)i * kPlayerShotSize;
		PlayerShotMotion& motion = player_shot_motion[i];
		const uint16_t state = *(const uint16_t*)(shot + kPlayerShotState);
		const uint16_t type = *(const uint16_t*)(shot + kPlayerShotType);
		if (state == 0) {
			memset(&motion, 0, sizeof(motion));
			continue;
		}
		const float* logical =
			(const float*)(shot + kPlayerShotLogicalPosition);
		const float* draw =
			(const float*)(shot + kPlayerShotDrawPosition);
		motion.Measure(draw, logical, kPlayerShotMaxStep, StepLimit::Axis, type, state);
	}
}

void reset_player_measurements() {
	memset(&player_step, 0, sizeof(player_step));
	memset(option_step, 0, sizeof(option_step));
	memset(player_shot_motion, 0, sizeof(player_shot_motion));
}

unsigned int poll_player_input() {
	// The game poller also updates the shared shot/focus hold counter,
	// the input latch immediately after it, and the controller button mask.
	auto* buttons = (uint32_t*)(game_base + rvas->controller_buttons);
	const uint32_t saved_buttons = *buttons;
	const unsigned int input = PlayerInterpolation::PollWithoutState<3>(
		input_update_original, (void*)(game_base + rvas->input_history));
	*buttons = saved_buttons;
	return input;
}

bool advance_player_and_options(float t) {
	if (current_frame_updates != 1 || replay_slow_active ||
		*(const uint32_t*)(game_base + rvas->game_mode) != 2 ||
		*(const uint8_t*)(game_base + rvas->update_blocked))
		return false;
	uint8_t* player = (uint8_t*)(game_base + rvas->player);
	const uint8_t state = player[kPlayerState];
	if (state == 1 || state == 2)
		return false;

	unsigned int input;
	if (*(const uint8_t*)(game_base + rvas->replay_mode)) {
		const auto* manager = *(const uint8_t* const*)(game_base + rvas->replay_manager);
		if (!PlayerInterpolation::ReplayNextInput(manager, &input))
			return false;
	} else {
#ifdef OILP_UI_TEXT_EDITOR
		if (EditorInput::Blocked())
			return false;
#endif
		input = poll_player_input();
	}
	const auto predicted = PlayerInterpolation::PredictStep(input,
		(const float*)(player + kPlayerX), (const float*)(player + kPlayerSpeed),
		(const float*)(player + kPlayerMoveMultiplierX),
		(const float*)(game_base + rvas->player_left_level));
	const float extra_x = (predicted.x - player_step.step_x) * t;
	const float extra_y = (predicted.y - player_step.step_y) * t;
	*(float*)(player + kPlayerX) += predicted.x * t;
	*(float*)(player + kPlayerY) += predicted.y * t;
	for (unsigned int option = 0; option < 2; ++option) {
		const uintptr_t offset = option == 0
			? kPlayerOption0 : kPlayerOption1;
		*(float*)(player + offset) +=
			option_step[option].step_x * t + extra_x;
		*(float*)(player + offset + 4) +=
			option_step[option].step_y * t + extra_y;
	}
	return true;
}

void advance_player_shots(float t) {
	projected_player_shot_count = 0;
	uint8_t* shots = (uint8_t*)(game_base + rvas->player + kPlayerShots);
	for (unsigned int i = 0; i < kPlayerShotCount; ++i) {
		uint8_t* shot = shots + (size_t)i * kPlayerShotSize;
		if (*(const uint16_t*)(shot + kPlayerShotState) == 0)
			continue;
		const PlayerShotMotion& motion = player_shot_motion[i];
		float* draw = (float*)(shot + kPlayerShotDrawPosition);
		draw[0] += motion.step.step_x * t;
		draw[1] += motion.step.step_y * t;
		++projected_player_shot_count;
	}
}

bool save_snapshot(Snapshot& snapshot, bool full) {
	return snapshot.draw.Save(game_base, rvas->draw_regions) &&
		(!full || snapshot.motion.Save(game_base, rvas->motion_regions));
}

void restore_snapshot(const Snapshot& snapshot, bool full) {
	snapshot.draw.Restore(game_base, rvas->draw_regions);
	if (full)
		snapshot.motion.Restore(game_base, rvas->motion_regions);
}

// The stage owns the VM array. Its pointer and count are identity checks only.
bool same_scene(const SceneState& state) {
	const auto* background = (const uint8_t*)(game_base + rvas->background_manager);
	return state.valid &&
		*(void* const*)(background + kBackgroundVmPointer) == state.background_vm_pointer &&
		*(const uint32_t*)(background + kBackgroundVmCount) == state.background_vm_count &&
		draw_task_context(rvas->render.fade_draw_callback) == state.fade_context &&
		draw_task_context(rvas->render.stage_transition_draw_callback) == state.transition_context;
}

void capture_scene_state(SceneState& state) {
	state.draw_origin =
		*(const uint64_t*)(game_base + rvas->draw_origin);
	state.draw_width =
		*(const uint32_t*)(game_base + rvas->draw_width);
	state.draw_height =
		*(const uint64_t*)(game_base + rvas->draw_height);
	state.draw_depth =
		*(const uint32_t*)(game_base + rvas->draw_depth);
	state.draw_screen = get_draw_screen_original();
	state.text_cursor =
		*(const uint32_t*)(game_base + rvas->ascii_text_cursor);
	memcpy(state.matrices,
		(const void*)(game_base + rvas->scene_matrices),
		kSceneMatricesSize);
	const auto* background = (const uint8_t*)(game_base + rvas->background_manager);
	state.background_color_dirty = *(const uint32_t*)(background + kBackgroundColorDirty);
	state.background_vm_count = *(const uint32_t*)(background + kBackgroundVmCount);
	state.background_vm_pointer = *(void* const*)(background + kBackgroundVmPointer);
	state.background_vm_size = 0;
	if (state.background_vm_pointer && state.background_vm_count <= kBackgroundVmMax) {
		state.background_vm_size = (size_t)state.background_vm_count * kBackgroundVmStride;
		memcpy(state.background_vms, state.background_vm_pointer, state.background_vm_size);
	}
	state.transition_context = draw_task_context(rvas->render.stage_transition_draw_callback);
	if (state.transition_context)
		state.transition_progress = *((const uint8_t*)state.transition_context + kTransitionProgress);
	memcpy(state.transition,
		(const void*)(game_base + rvas->stage_transition_state),
		kStageTransitionStateSize);
	state.fade_context = draw_task_context(rvas->render.fade_draw_callback);
	if (state.fade_context != nullptr) {
		memcpy(state.fade, state.fade_context,
			kFadeManagerSize);
	}
	state.valid = true;
}

void restore_scene_state(const SceneState& state) {
	*(uint64_t*)(game_base + rvas->draw_origin) = state.draw_origin;
	*(uint32_t*)(game_base + rvas->draw_width) = state.draw_width;
	*(uint64_t*)(game_base + rvas->draw_height) = state.draw_height;
	*(uint32_t*)(game_base + rvas->draw_depth) = state.draw_depth;
	set_draw_screen_original(state.draw_screen);
	*(uint32_t*)(game_base + rvas->ascii_text_cursor) =
		state.text_cursor;
	memcpy((void*)(game_base + rvas->scene_matrices),
		state.matrices, kSceneMatricesSize);
	if (!same_scene(state))
		return;
	*(uint32_t*)(game_base + rvas->background_manager + kBackgroundColorDirty) =
		state.background_color_dirty;
	if (state.background_vm_size)
		memcpy(state.background_vm_pointer, state.background_vms, state.background_vm_size);
	memcpy((void*)(game_base + rvas->stage_transition_state),
		state.transition, kStageTransitionStateSize);
	if (state.transition_context)
		*((uint8_t*)state.transition_context + kTransitionProgress) = state.transition_progress;
	if (state.fade_context != nullptr) {
		memcpy(state.fade_context, state.fade,
			kFadeManagerSize);
	}
}

void prepare_scene_draw() {
	restore_scene_state(scene_state);
	((ResetDrawStateFunction)(game_base + rvas->reset_draw_state))();
	if (frame_draw_state_valid)
		((RestoreDrawStateFunction)(game_base + rvas->restore_draw_state))(frame_draw_state);
	apply_scene_matrices(scene_state.matrices);
}

void forget_anm_cache() {
	uint8_t* anm = *(uint8_t**)(game_base + rvas->render.ascii_manager);
	if (anm == nullptr)
		return;
	*(int*)(anm + kAnmCurrentTexture) = -1;
	*(uint8_t*)(anm + kAnmBlendMode) = 0xFF;
	*(uint8_t*)(anm + kAnmColorOp) = 0xFF;
	*(uint8_t*)(anm + kAnmRenderMode) = 0xFF;
	*(uint8_t*)(anm + kAnmFocusFlag) = 0xFF;
	*(void**)(anm + kAnmCurrentSprite) = nullptr;
}

void* draw_task_context(uintptr_t callback_rva) {
	uint8_t* task = (uint8_t*)(game_base + rvas->render.draw_task_root);
	while (task != nullptr) {
		if (*(uintptr_t*)(task + 0x08) == game_base + callback_rva)
			return *(void**)(task + 0x38);
		task = *(uint8_t**)(task + 0x28);
	}
	return nullptr;
}

bool transition_draw_active() {
	void* fade_context = draw_task_context(rvas->render.fade_draw_callback);
	if (fade_context != nullptr &&
		*(const int*)((const uint8_t*)fade_context + 0x30) != 0)
		return true;
	void* transition_context =
		draw_task_context(rvas->render.stage_transition_draw_callback);
	return transition_context != nullptr &&
		*((const uint8_t*)transition_context + kTransitionProgress) != 0;
}

// The main loop resets the camera even on ticks that skip the update.
void prepare_slow_frame_draw() {
	restore_snapshot(logic_snapshot, false);
	prepare_scene_draw();
	forget_anm_cache();
	clear_game_depth();
	d3d11_clear_current_depth();
}

bool interpolation_eligible() {
	if (X64Config::Interpolation == 0 && X64Config::InterpolationFPS == 0)
		return false;
	if (transition_draw_active())
		return false;
	// Replay slowdown deliberately skips logic updates, but its presentation
	// cadence must stay at the display rate. Duplicate the last logic state
	// on those frames instead of dropping to one presentation per update.
	if (!full_snapshot_valid || (current_frame_updates == 0 && !replay_slow_active))
		return false;
	if (current_frame_updates > 1)
		return false;
	if (*(const uint8_t*)(game_base + rvas->update_blocked) != 0)
		return false;
	return Limiter::PresentRate() > Limiter::game_fps;
}

bool replay_slow_requested() {
	if (!Config::ReplaySpeedControl)
		return false;
	if (*(const uint8_t*)(game_base + rvas->replay_mode) == 0 ||
		*(const uint8_t*)(game_base + rvas->replay_speed_blocked) != 0 ||
		*(const uint8_t*)(game_base + rvas->replay_fast_blocked) != 0 ||
		*(const uint32_t*)(game_base + rvas->game_mode) != 2 ||
		*(const uint8_t*)(game_base + rvas->update_blocked) != 0) {
		return false;
	}
	if (transition_draw_active())
		return false;
	const uint32_t input =
		*(const uint32_t*)(game_base + rvas->input_state);
	if ((input & 0x8000) != 0)
		return false;
	return (physical_input_state & 0x04) != 0;
}

void begin_replay_slow() {
	replay_slow_stream = *(const int*)(game_base + rvas->audio_stream);
	replay_slow_bgm_start = replay_slow_stream >= 0 &&
		*(const uint8_t*)(game_base + rvas->audio_active) != 0
		? ((AudioPositionFunction)(game_base + rvas->audio_position))(
			replay_slow_stream)
		: -1;
	replay_slow_frames = 0;
	replay_slow_ticks = 0;
	replay_slow_debt = 0.0;
	replay_slow_active = true;
}

void track_replay_slow_bgm() {
	if (!replay_slow_active)
		return;
	const int stream = *(const int*)(game_base + rvas->audio_stream);
	if (stream == replay_slow_stream) {
		if (stream >= 0 &&
			*(const uint8_t*)(game_base + rvas->audio_active) != 0 &&
			replay_slow_bgm_start < 0) {
			const int64_t position =
				((AudioPositionFunction)(game_base +
					rvas->audio_position))(stream);
			if (position >= 0) {
				replay_slow_bgm_start = position;
				replay_slow_frames = 0;
				replay_slow_ticks = 0;
				replay_slow_debt = 0.0;
			}
		}
		return;
	}
	replay_slow_stream = stream;
	replay_slow_bgm_start = stream >= 0 &&
		*(const uint8_t*)(game_base + rvas->audio_active) != 0
		? ((AudioPositionFunction)(game_base + rvas->audio_position))(stream)
		: -1;
	replay_slow_frames = 0;
	replay_slow_ticks = 0;
	replay_slow_debt = 0.0;
}

void end_replay_slow() {
	if (replay_slow_active && replay_slow_stream >= 0 &&
		(replay_slow_frames > 0 || replay_slow_bgm_start >= 0)) {
		int64_t sample_rate =
			((AudioSampleRateFunction)(game_base +
				rvas->audio_sample_rate))(replay_slow_stream);
		if (sample_rate <= 0)
			sample_rate = 44100;
		const int64_t bytes_per_frame = sample_rate / 60;
		const int64_t position =
			((AudioPositionFunction)(game_base + rvas->audio_position))(
				replay_slow_stream);
		if (position >= 0) {
			int64_t target = replay_slow_bgm_start >= 0
				? replay_slow_bgm_start +
					(int64_t)replay_slow_frames * bytes_per_frame
				: position - (int64_t)(
					replay_slow_debt * bytes_per_frame + 0.5);
			if (target < 0)
				target = 0;
			const bool looping =
				*(const uint8_t*)(game_base + rvas->audio_loop_flag) != 0;
			if (looping) {
				const int64_t loop_start =
					*(const int64_t*)(game_base + rvas->audio_loop_points);
				const int64_t loop_end = *(const int64_t*)(
					game_base + rvas->audio_loop_points + sizeof(int64_t));
				if (loop_end > loop_start) {
					const int64_t loop_length = loop_end - loop_start;
					while (target >= loop_end)
						target -= loop_length;
				}
			} else {
				const int64_t length =
					((AudioLengthFunction)(game_base +
						rvas->audio_length))(replay_slow_stream);
				if (length > 0 && target >= length)
					target = -1;
			}
			if (target >= 0) {
				((AudioSeekFunction)(game_base + rvas->audio_seek))(
					target, replay_slow_stream);
			}
		}
	}
	replay_slow_active = false;
	replay_slow_stream = -1;
	replay_slow_bgm_start = -1;
	replay_slow_frames = 0;
	replay_slow_ticks = 0;
	replay_slow_debt = 0.0;
}

static SceneState normal_scene;

bool save_normal_draw(uint8_t* normal_draw_state) {
	auto* anm = *(uint8_t**)(game_base + rvas->render.ascii_manager);
	if (!anm || !same_scene(scene_state))
		return false;
	capture_scene_state(normal_scene);
	((SaveDrawStateFunction)(game_base + rvas->save_draw_state))(
		normal_draw_state, (char)*(anm + kAnmFocusFlag));
	return save_snapshot(post_draw_snapshot, true);
}

bool prepare_extra_draw() {
	if (!same_scene(scene_state))
		return false;
	restore_snapshot(logic_snapshot, true);
	prepare_scene_draw();
	clear_game_depth();
	return true;
}

void project(float t) {
	if (!replay_slow_active &&
		X64Config::InterpolateBulletsAndLasers) {
		advance_bullets(t);
		advance_lasers(t);
	}
	// The enclosing snapshot restores every field touched by the draw pass.
	const bool player_projected = X64Config::InterpolatePlayerBody &&
		advance_player_and_options(t);
	if (!replay_slow_active &&
		X64Config::InterpolatePlayerShots)
		advance_player_shots(t);
	InterpolationDiag::Report(
		player_projected ? 1u : 0u,
		player_projected &&
			*(const uint8_t*)(game_base + rvas->player + kPlayerOptionsVisible) != 0 &&
			(*(const uint8_t*)(game_base + rvas->player + kPlayerState) == 0 ||
			 *(const uint8_t*)(game_base + rvas->player + kPlayerState) == 3)
			? 2u
			: 0u,
		!replay_slow_active && X64Config::InterpolatePlayerShots
			? projected_player_shot_count
			: 0u,
		!replay_slow_active && X64Config::InterpolateBulletsAndLasers
			? projected_bullet_count
			: 0u,
		!replay_slow_active && X64Config::InterpolateBulletsAndLasers
			? projected_laser_count
			: 0u);
}

void compose_and_present() {
	compose_original((void*)(game_base + rvas->dw_user));
	present_thunk_original();
}

void restore_normal_draw(uint8_t* normal_draw_state) {
	restore_snapshot(post_draw_snapshot, true);
	restore_scene_state(normal_scene);
	apply_scene_matrices(normal_scene.matrices);
	((RestoreDrawStateFunction)(game_base + rvas->restore_draw_state))(normal_draw_state);
	forget_anm_cache();
}

void write_diagnostic() {
	wchar_t path[1024] = {};
	if (!GetModuleFileNameW(nullptr, path, _countof(path)))
		return;
	wchar_t* slash = wcsrchr(path, L'\\');
	if (slash == nullptr)
		return;
	slash[1] = L'\0';
	wcscat_s(path, L"oilp_diag.txt");
	FILE* file = nullptr;
	if (_wfopen_s(&file, path, L"w") != 0 || file == nullptr)
		return;

	const uint8_t* player = (const uint8_t*)(game_base + rvas->player);
	const uint32_t input =
		*(const uint32_t*)(game_base + rvas->input_state);
	const uint32_t previous =
		*(const uint32_t*)(game_base + rvas->previous_input_state);
	fprintf(file, "OpenInputLagPatch x64 diagnostics\n");
	fprintf(file, "version: th06c, module base 0x%p, process %lu\n",
		(void*)game_base, (unsigned long)GetCurrentProcessId());
	fprintf(file,
		"config: GameFPS %u, ReplaySpeedControl %d, "
		"Interpolation %d, InterpolationFPS %u, "
		"BulletsAndLasers %d, PlayerBody %d, PlayerShots %d, "
		"ForceFlipDiscard %d, AllowTearing %d, FullscreenRefreshRate %d\n",
		Config::GameFPS, Config::ReplaySpeedControl ? 1 : 0,
		X64Config::Interpolation, X64Config::InterpolationFPS,
		X64Config::InterpolateBulletsAndLasers ? 1 : 0,
		X64Config::InterpolatePlayerBody ? 1 : 0,
		X64Config::InterpolatePlayerShots ? 1 : 0,
		X64Config::ForceFlipDiscard ? 1 : 0,
		X64Config::AllowTearing ? 1 : 0,
		(int)Config::FullscreenRefreshRate);
	fprintf(file,
		"hooks: update %d, inline limiter %d, main loop %d, present call %d, "
		"swap chain %d, legacy swap chain %d\n",
		update_chain_hook_installed ? 1 : 0,
		inline_limiter_patched ? 1 : 0,
		main_loop_hook_installed ? 1 : 0,
		present_call_hook_installed ? 1 : 0,
		swapchain_hook_installed ? 1 : 0,
		legacy_swapchain_hook_installed ? 1 : 0);
	fprintf(file,
		"renderer backend %u, swap chain path %u, result 0x%08lX, "
		"FLIP_DISCARD %d, windowed %d, tearing %d\n",
		*(const uint32_t*)(game_base + rvas->renderer_backend),
		swapchain_creation_path, (unsigned long)swapchain_creation_result,
		d3d11_swapchain_is_flip_discard() ? 1 : 0,
		d3d11_swapchain_is_windowed() ? 1 : 0,
		d3d11_swapchain_allows_tearing() ? 1 : 0);
	d3d11_write_diagnostics(file);
	fprintf(file,
		"frame %u: updates %u, logic fps %.2f, display %uHz, "
		"rate %.3f, extras total %llu, owed %.3f, eligible %d\n",
		frame_number, current_frame_updates, Limiter::game_fps,
		Limiter::DisplayRefresh(), Limiter::PresentRate(),
		InterpolationDiag::Completed(),
		FrameInterpolation::Phase(), interpolation_eligible() ? 1 : 0);
	InterpolationDiag::WriteTotals(file);
	fprintf(file, "input 0x%08lX, previous 0x%08lX, mode %u, blocked %u\n",
		(unsigned long)input, (unsigned long)previous,
		*(const uint32_t*)(game_base + rvas->game_mode),
		(unsigned int)*(const uint8_t*)(game_base + rvas->update_blocked));
	fprintf(file, "physical input 0x%08lX, scene state %d\n",
		(unsigned long)physical_input_state, scene_state.valid ? 1 : 0);
	fprintf(file, "replay mode %u, speed blocked %u, fast blocked %u\n",
		(unsigned int)*(const uint8_t*)(game_base + rvas->replay_mode),
		(unsigned int)*(const uint8_t*)(game_base +
			rvas->replay_speed_blocked),
		(unsigned int)*(const uint8_t*)(game_base +
			rvas->replay_fast_blocked));
	fprintf(file, "replay slow requested %d, skip counter %u\n",
		replay_slow_requested() ? 1 : 0, replay_slow_skip_counter);
	fprintf(file, "replay slow active %d, stream %d, start %lld, "
		"frames %llu, ticks %llu, debt %.2f\n",
		replay_slow_active ? 1 : 0,
		replay_slow_stream, (long long)replay_slow_bgm_start,
		(unsigned long long)replay_slow_frames,
		(unsigned long long)replay_slow_ticks, replay_slow_debt);
	if (replay_slow_stream >= 0) {
		const int64_t position =
			((AudioPositionFunction)(game_base + rvas->audio_position))(
				replay_slow_stream);
		const int64_t sample_rate =
			((AudioSampleRateFunction)(game_base +
				rvas->audio_sample_rate))(replay_slow_stream);
		fprintf(file, "bgm position %lld, sample rate %lld\n",
			(long long)position, (long long)sample_rate);
	} else {
		fprintf(file, "bgm position -, sample rate -\n");
	}
	fprintf(file, "frame draw state %d\n",
		frame_draw_state_valid ? 1 : 0);
	fprintf(file, "transition gate %d, background VM bytes %llu\n",
		transition_draw_active() ? 1 : 0,
		(unsigned long long)scene_state.background_vm_size);
	fprintf(file, "scene screen %d, origin %lld, size %ux%u, depth %08X\n",
		scene_state.draw_screen,
		(long long)scene_state.draw_origin,
		scene_state.draw_width,
		(unsigned int)scene_state.draw_height,
		scene_state.draw_depth);
	fprintf(file, "player %.3f,%.3f state %u, step %.4f,%.4f\n",
		*(const float*)(player + kPlayerX),
		*(const float*)(player + kPlayerY),
		(unsigned int)*(const uint8_t*)(player + kPlayerState),
		player_step.step_x, player_step.step_y);
	fprintf(file, "options: %.3f,%.3f step %.4f,%.4f; "
		"%.3f,%.3f step %.4f,%.4f\n",
		*(const float*)(player + kPlayerOption0),
		*(const float*)(player + kPlayerOption0 + 4),
		option_step[0].step_x, option_step[0].step_y,
		*(const float*)(player + kPlayerOption1),
		*(const float*)(player + kPlayerOption1 + 4),
		option_step[1].step_x, option_step[1].step_y);
	unsigned int active_shots = 0;
	for (unsigned int i = 0; i < kPlayerShotCount; ++i) {
		const uint8_t* shot = player + kPlayerShots +
			(size_t)i * kPlayerShotSize;
		if (*(const uint16_t*)(shot + kPlayerShotState) != 0)
			++active_shots;
	}
	fprintf(file, "player shots active %u, lasers active ", active_shots);
	unsigned int active_lasers = 0;
	for (unsigned int i = 0; i < kLaserCount; ++i) {
		if (*(const uint8_t*)(game_base + rvas->laser_slots +
				(size_t)i * kLaserSize + kLaserActive) != 0)
			++active_lasers;
	}
	fprintf(file, "%u, angle jumps %u\n", active_lasers, laser_angle_jumps);
	fprintf(file, "last extra: bullets %u, lasers %u\n",
		projected_bullet_count, projected_laser_count);
	fclose(file);
	printf("Wrote oilp_diag.txt\n");
}

void check_diagnostic_hotkey() {
	const bool down = X64Imgui::HotkeyDown(Config::DiagKey);
	if (down && !diag_key_down)
		write_diagnostic();
	diag_key_down = down;
}

char __fastcall update_chain_hook(void* chain) {
	if (extra_render_active)
		return 0;
	if (replay_slow_requested()) {
		if (!replay_slow_active) {
			begin_replay_slow();
			replay_slow_skip_counter = 0;
		} else {
			track_replay_slow_bgm();
		}
		const unsigned int divisor = X64Config::ReplaySlowDiv;
		if (replay_slow_skip_counter % divisor != 0 && same_scene(scene_state)) {
			++replay_slow_skip_counter;
			prepare_slow_frame_draw();
			physical_input_state = (uint32_t)input_update_original();
			return 0;
		}
		++replay_slow_skip_counter;
	} else {
		if (replay_slow_active)
			end_replay_slow();
		replay_slow_skip_counter = 0;
	}
	if (replay_slow_active) {
		++replay_slow_frames;
	}
	scene_state.valid = false;
	full_snapshot_valid = false;
	frame_draw_state_valid = false;
	++logic_updates_this_frame;
	const char result = update_chain_original(chain);
	const bool interpolate = result == 0 && logic_updates_this_frame == 1 &&
		Limiter::PresentRate() > Limiter::game_fps &&
		!*(const uint8_t*)(game_base + rvas->update_blocked) && !transition_draw_active();
	if (result == 0 && (interpolate || replay_slow_active) &&
		save_snapshot(logic_snapshot, interpolate)) {
		uint8_t* anm = *(uint8_t**)(game_base + rvas->render.ascii_manager);
		if (anm != nullptr) {
			((SaveDrawStateFunction)(game_base + rvas->save_draw_state))(
				frame_draw_state, (char)*(anm + kAnmFocusFlag));
			frame_draw_state_valid = true;
		}
		capture_scene_state(scene_state);
		full_snapshot_valid = interpolate;
	}
	return result;
}

int __fastcall input_update_hook() {
	// Replay playback overwrites the low 10 bits of the game input with recorded data. Keep the
	// raw result here so replay slowdown follows the currently held game key.
	const int result = input_update_original();
	physical_input_state = (uint32_t)result;
#ifdef OILP_UI_TEXT_EDITOR
	if (EditorInput::Blocked()) {
		physical_input_state = 0;
		*(uint32_t*)(game_base + rvas->input_state) = 0;
		return 0;
	}
#endif
	return result;
}

int64_t __fastcall main_loop_hook(int64_t argument) {
	Limiter::Tick();
	return main_loop_original(argument);
}

int64_t __fastcall present_call_hook() {
	if (!d3d11_modules_loaded() || d3d11_is_shutting_down())
		return 0;
	const int64_t result = present_thunk_original();
	LARGE_INTEGER normal_end;
	QueryPerformanceCounter(&normal_end);
	Limiter::MarkFrameWorkEnd();
	if (extra_render_active)
		return result;

	current_frame_updates = logic_updates_this_frame;
	logic_updates_this_frame = 0;
	const uint32_t input =
		*(const uint32_t*)(game_base + rvas->input_state);
	const bool replay_fast =
		*(const uint8_t*)(game_base + rvas->replay_mode) != 0 &&
		(input & 0x8000) != 0;
	if (replay_fast_was_active && !replay_fast)
		Limiter::Resync();
	replay_fast_was_active = replay_fast;
	if (current_frame_updates == 1)
		measure_player_and_shots();
	else
		reset_player_measurements();
	if (current_frame_updates == 1)
		measure_lasers();
	else
		memset(laser_motion, 0, sizeof(laser_motion));
	Limiter::PollTargetFPS();
	if (d3d11_modules_loaded())
		FullRedraw::Present11(normal_end);
	if (replay_slow_active) {
		++replay_slow_ticks;
		if (replay_slow_ticks > replay_slow_frames) {
			replay_slow_debt =
				(double)(replay_slow_ticks - replay_slow_frames);
		}
	}
	++frame_number;
	check_diagnostic_hotkey();
	return result;
}

HRESULT __fastcall create_swapchain_hook(
	IUnknown* device, HWND window, const DXGI_SWAP_CHAIN_DESC1* desc,
	const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* fullscreen,
	IDXGIOutput* output, IDXGISwapChain1** swapchain) {
	if (create_swapchain_original == nullptr || desc == nullptr)
		return E_POINTER;
	// DxLib has already released its own swap chain when it asks for a new
	// one. Drop the tracking reference first so the old swap chain cannot
	// block the new fullscreen/windowed transition.
	d3d11_prepare_swapchain_recreate();
	HRESULT result;
	const bool exclusive_fullscreen =
		fullscreen != nullptr && !fullscreen->Windowed;
	if (X64Config::ForceFlipDiscard && !exclusive_fullscreen) {
		DXGI_SWAP_CHAIN_DESC1 adjusted = *desc;
		d3d11_prepare_flip_discard(&adjusted,
			X64Config::AllowTearing != FALSE);
		swapchain_creation_path = 1;
		result = create_swapchain_original(
			device, window, &adjusted, fullscreen, output, swapchain);
		swapchain_creation_result = result;
		if (SUCCEEDED(result) && swapchain != nullptr &&
			!d3d11_validate_swapchain(*swapchain)) {
			if (*swapchain != nullptr) {
				(*swapchain)->Release();
				*swapchain = nullptr;
			}
			result = E_FAIL;
			swapchain_creation_result = result;
		}
		if (FAILED(result)) {
			d3d11_prepare_flip_discard(&adjusted, false);
			result = create_swapchain_original(
				device, window, &adjusted, fullscreen, output, swapchain);
			swapchain_creation_result = result;
			if (SUCCEEDED(result) && swapchain != nullptr &&
				!d3d11_validate_swapchain(*swapchain)) {
				if (*swapchain != nullptr) {
					(*swapchain)->Release();
					*swapchain = nullptr;
				}
				result = E_FAIL;
				swapchain_creation_result = result;
			}
		}
		if (FAILED(result)) {
			swapchain_creation_path = 2;
			result = create_swapchain_original(
				device, window, desc, fullscreen, output, swapchain);
			swapchain_creation_result = result;
			if (SUCCEEDED(result) && swapchain != nullptr &&
				!d3d11_validate_swapchain(*swapchain)) {
				if (*swapchain != nullptr) {
					(*swapchain)->Release();
					*swapchain = nullptr;
				}
				result = E_FAIL;
				swapchain_creation_result = result;
			}
		}
	} else {
		swapchain_creation_path = exclusive_fullscreen ? 4 : 3;
		DXGI_SWAP_CHAIN_FULLSCREEN_DESC adjusted_fullscreen = {};
		const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* use_fullscreen =
			fullscreen;
		if (exclusive_fullscreen) {
			const UINT refresh = d3d11_fullscreen_refresh_override(window,
				desc->Width, desc->Height);
			if (refresh != 0) {
				adjusted_fullscreen = *fullscreen;
				adjusted_fullscreen.RefreshRate.Numerator = refresh;
				adjusted_fullscreen.RefreshRate.Denominator = 1;
				use_fullscreen = &adjusted_fullscreen;
			}
		}
		result = create_swapchain_original(
			device, window, desc, use_fullscreen, output, swapchain);
		swapchain_creation_result = result;
		if (SUCCEEDED(result) && swapchain != nullptr &&
			!d3d11_validate_swapchain(*swapchain)) {
			if (*swapchain != nullptr) {
				(*swapchain)->Release();
				*swapchain = nullptr;
			}
			result = E_FAIL;
			swapchain_creation_result = result;
		}
		if (FAILED(result) && use_fullscreen != fullscreen) {
			result = create_swapchain_original(
				device, window, desc, fullscreen, output, swapchain);
			swapchain_creation_result = result;
			if (SUCCEEDED(result) && swapchain != nullptr &&
				!d3d11_validate_swapchain(*swapchain)) {
				if (*swapchain != nullptr) {
					(*swapchain)->Release();
					*swapchain = nullptr;
				}
				result = E_FAIL;
				swapchain_creation_result = result;
			}
		}
	}
	if (SUCCEEDED(result) && swapchain != nullptr &&
		*swapchain != nullptr)
		d3d11_install_swapchain_present_hook(*swapchain);
	return result;
}

HRESULT __fastcall legacy_create_swapchain_hook(
	DXGI_SWAP_CHAIN_DESC* desc, IDXGISwapChain** swapchain) {
	if (legacy_create_swapchain_original == nullptr || desc == nullptr)
		return E_POINTER;
	d3d11_prepare_swapchain_recreate();
	swapchain_creation_path = 4;
	DXGI_SWAP_CHAIN_DESC adjusted = *desc;
	DXGI_SWAP_CHAIN_DESC* use_desc = desc;
	if (!desc->Windowed) {
		const UINT refresh = d3d11_fullscreen_refresh_override(desc->OutputWindow,
			desc->BufferDesc.Width, desc->BufferDesc.Height);
		if (refresh != 0) {
			adjusted.BufferDesc.RefreshRate.Numerator = refresh;
			adjusted.BufferDesc.RefreshRate.Denominator = 1;
			use_desc = &adjusted;
		}
	}
	HRESULT result =
		legacy_create_swapchain_original(use_desc, swapchain);
	swapchain_creation_result = result;
	if (SUCCEEDED(result) && swapchain != nullptr &&
		!d3d11_validate_swapchain(*swapchain)) {
		if (*swapchain != nullptr) {
			(*swapchain)->Release();
			*swapchain = nullptr;
		}
		result = E_FAIL;
		swapchain_creation_result = result;
	}
	if (FAILED(result) && use_desc != desc) {
		const HRESULT fallback =
			legacy_create_swapchain_original(desc, swapchain);
		swapchain_creation_result = fallback;
		if (SUCCEEDED(fallback) && swapchain != nullptr &&
			!d3d11_validate_swapchain(*swapchain)) {
			if (*swapchain != nullptr) {
				(*swapchain)->Release();
				*swapchain = nullptr;
			}
			swapchain_creation_result = E_FAIL;
			return E_FAIL;
		}
		if (SUCCEEDED(fallback) && swapchain != nullptr &&
			*swapchain != nullptr)
			d3d11_install_swapchain_present_hook(*swapchain);
		return fallback;
	}
	if (SUCCEEDED(result) && swapchain != nullptr &&
		*swapchain != nullptr)
		d3d11_install_swapchain_present_hook(*swapchain);
	return result;
}

// The call sites and their targets move independently between builds.
static bool call_matches(uintptr_t site, uintptr_t target) {
	const auto* code = (const uint8_t*)(game_base + site);
	int32_t displacement;
	memcpy(&displacement, code + 1, sizeof(displacement));
	return code[0] == 0xE8 && site + 5 + displacement == target;
}

static bool limiter_matches() {
	const auto* code = (const uint8_t*)(game_base + rvas->inline_limiter);
	int32_t displacement;
	memcpy(&displacement, code + 2, sizeof(displacement));
	return code[0] == 0xFF && code[1] == 0x15 &&
		rvas->inline_limiter + 6 + displacement == rvas->limiter_clock_slot;
}

bool install_hooks() {
	static const uint8_t update_expected[] = {
		0x40, 0x57, 0x41, 0x56, 0x48, 0x83, 0xEC, 0x28,
	};
	static const uint8_t swapchain_expected[] = {
		0x48, 0x83, 0xEC, 0x48, 0x4C, 0x8B, 0xD9,
	};
	static const uint8_t replay_fast_expected[] = {
		0x83, 0xFB, 0x07,
	};
	if (!hook_matches(rvas->update_chain, update_expected,
			sizeof(update_expected)) ||
		!limiter_matches() ||
		!call_matches(rvas->main_loop_call, rvas->main_loop) ||
		!call_matches(rvas->present_call, rvas->present_thunk) ||
		!call_matches(rvas->input_update_call, rvas->input_update) ||
		!hook_matches(rvas->create_swap_chain_for_hwnd, swapchain_expected,
			sizeof(swapchain_expected)) ||
		!hook_matches(rvas->replay_fast_limit - 2, replay_fast_expected,
			sizeof(replay_fast_expected))) {
		printf("TH06C: hook prologue mismatch\n");
		return false;
	}

	compose_original = (ComposeFunction)(game_base + rvas->compose);
	main_loop_original = (MainLoopFunction)(game_base + rvas->main_loop);
	present_thunk_original =
		(PresentThunkFunction)(game_base + rvas->present_thunk);
	get_draw_screen_original =
		(GetDrawScreenFunction)(game_base + rvas->get_draw_screen);
	set_draw_screen_original =
		(SetDrawScreenFunction)(game_base + rvas->set_draw_screen);
	input_update_original =
		(InputUpdateFunction)(game_base + rvas->input_update);
	update_chain_original = (UpdateChainFunction)install_x64_detour(
		(void*)(game_base + rvas->update_chain), (void*)&update_chain_hook,
		sizeof(update_expected));
	patch_jmp((void*)(game_base + rvas->inline_limiter),
		(void*)(game_base + rvas->native_fps));
	inline_limiter_patched = true;
	patch_call((void*)(game_base + rvas->main_loop_call),
		(void*)&main_loop_hook);
	main_loop_hook_installed = true;
	patch_call((void*)(game_base + rvas->present_call),
		(void*)&present_call_hook);
	present_call_hook_installed = true;
	patch_call((void*)(game_base + rvas->input_update_call),
		(void*)&input_update_hook);
	input_update_hook_installed = true;
	create_swapchain_original =
		(CreateSwapChainForHwndFunction)install_x64_detour(
			(void*)(game_base + rvas->create_swap_chain_for_hwnd),
			(void*)&create_swapchain_hook,
			sizeof(swapchain_expected));
	if (!d3d11_install_screen_change_hook(
			game_base + rvas->screen_change_mode)) {
		printf("TH06C: screen mode change at RVA 0x%llX does not match\n",
			(unsigned long long)rvas->screen_change_mode);
	}
	if (call_matches(rvas->legacy_swap_chain_call, rvas->legacy_swap_chain)) {
		legacy_create_swapchain_original =
			(CreateSwapChainFunction)(game_base + rvas->legacy_swap_chain);
		patch_call((void*)(game_base + rvas->legacy_swap_chain_call),
			(void*)&legacy_create_swapchain_hook);
		legacy_swapchain_hook_installed = true;
	}
	update_chain_hook_installed = update_chain_original != nullptr;
	swapchain_hook_installed = create_swapchain_original != nullptr;
	apply_replay_fast_rate();
	legacy_swapchain_hook_installed =
		legacy_create_swapchain_original != nullptr;
	return update_chain_hook_installed && inline_limiter_patched &&
		main_loop_hook_installed && present_call_hook_installed &&
		input_update_hook_installed &&
		(swapchain_hook_installed || legacy_swapchain_hook_installed);
}

void apply_replay_fast_rate() {
	if (!update_chain_hook_installed || !present_call_hook_installed)
		return;
	uint8_t limit = (uint8_t)(X64Config::EffectiveReplayFastRate() - 1);
	patch_bytes((void*)(game_base + rvas->replay_fast_limit),
		&limit, sizeof(limit));
}
}

static void install_patches(const Th06c::GameRvas& version) {
	using namespace Th06c;
	if (installed)
		return;
	installed = true;
	rvas = &version;
	game_base = (uintptr_t)GetModuleHandleW(nullptr);
	if (game_base == 0) {
		printf("TH06C: game module is unavailable\n");
		return;
	}
	Limiter::external_game_fps = nullptr;
	Limiter::PollTargetFPS();
	if (!install_hooks()) {
		printf("TH06C: runtime hooks were not installed\n");
		return;
	}
	printf("TH06C: runtime entry installed, interpolation %d/%u, "
		"bullets/lasers %d, player %d, player shots %d\n",
		X64Config::Interpolation, X64Config::InterpolationFPS,
		X64Config::InterpolateBulletsAndLasers ? 1 : 0,
		X64Config::InterpolatePlayerBody ? 1 : 0,
		X64Config::InterpolatePlayerShots ? 1 : 0);
}

void th06c_install_patches_103a() {
	install_patches(Th06c::kV103a);
}

void th06c_install_patches_103b() {
	install_patches(Th06c::kV103b);
}

FPSTarget th06c_replay_callback() {
	return FPSTarget::Game;
}

void th06c_apply_replay_fast_rate() {
	using namespace Th06c;
	apply_replay_fast_rate();
}
