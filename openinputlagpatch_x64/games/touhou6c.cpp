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
#include "patch_util.h"
#include "player_interpolation.h"
#include "x64_config.h"
#include "x64_games.h"
#include "touhou6c.h"
#ifdef OILP_UI_TEXT_EDITOR
#include "editor_input_x64.h"
#endif

namespace {
constexpr uintptr_t kUpdateChainRva = 0x256B0;
constexpr uintptr_t kPresentThunkRva = 0x755C0;
constexpr uintptr_t kPresentCallRva = 0x25B0B;
constexpr uintptr_t kMainLoopCallRva = 0x2C627;
constexpr uintptr_t kMainLoopRva = 0x258A0;
constexpr uintptr_t kInlineLimiterRva = 0x25B10;
constexpr uintptr_t kNativeFpsRva = 0x25C61;
constexpr uintptr_t kReplayFastLimitRva = 0x25957;
constexpr uintptr_t kInputUpdateCallRva = 0x583C4;
constexpr uintptr_t kInputUpdateRva = 0xFA80;
constexpr uintptr_t kComposeRva = 0x592D0;
constexpr uintptr_t kCreateSwapChainForHwndRva = 0x252200;
constexpr uintptr_t kLegacySwapChainRva = 0x252530;
constexpr uintptr_t kLegacySwapChainCallRva = 0x234EBD;
constexpr uintptr_t kScreenChangeModeRva = 0x72180;
constexpr uintptr_t kDwUserRva = 0xBC2580;
constexpr uintptr_t kDrawTaskRootRva = 0x3EC5B0;
constexpr uintptr_t kGameDrawCallbackRva = 0x366D0;
constexpr uintptr_t kFadeDrawCallbackRva = 0x18AA0;
constexpr uintptr_t kStageTransitionDrawCallbackRva = 0x24100;
constexpr uintptr_t kAsciiManagerRva = 0x9552D0;
constexpr uintptr_t kAsciiTextCount = 0x32B9C;
constexpr uintptr_t kAsciiTextData = 0x22C3C;
constexpr uintptr_t kAsciiTextStride = 0x32BA0;
constexpr uintptr_t kAsciiTextCursorRva = 0x3E64A0;
constexpr uintptr_t kFlushTextRva = 0x62330;
constexpr uintptr_t kResetDrawStateRva = 0x591D0;
constexpr uintptr_t kSaveDrawStateRva = 0x55730;
constexpr uintptr_t kRestoreDrawStateRva = 0x55830;
constexpr uintptr_t kGetDrawScreenRva = 0x63A60;
constexpr uintptr_t kSetDrawScreenRva = 0x76220;
constexpr uintptr_t kSetViewMatrixRva = 0x77750;
constexpr uintptr_t kSetProjectionMatrixRva = 0x775F0;
constexpr uintptr_t kClearDepthRva = 0x5F380;
constexpr uintptr_t kAnmCurrentTexture = 0x1CB50;
constexpr uintptr_t kAnmBlendMode = 0x1CB54;
constexpr uintptr_t kAnmColorOp = 0x1CB55;
constexpr uintptr_t kAnmRenderMode = 0x1CB56;
constexpr uintptr_t kAnmFocusFlag = 0x1CB57;
constexpr uintptr_t kAnmCurrentSprite = 0x1CB58;
constexpr size_t kDrawStateSize = 64;
constexpr size_t kFadeDrawStateSize = 0x40;
constexpr size_t kFadeManagerSize = 0x1178;
constexpr uintptr_t kDrawOriginRva = 0xBC28FC;
constexpr uintptr_t kDrawWidthRva = 0xBC2904;
constexpr uintptr_t kDrawHeightRva = 0xBC2908;
constexpr uintptr_t kDrawDepthRva = 0xBC2910;
constexpr uintptr_t kSceneMatricesRva = 0xBC2828;
constexpr size_t kSceneMatricesSize = 0x80;
constexpr uintptr_t kBackgroundManagerRva = 0x3EEF30;
constexpr size_t kBackgroundManagerSize = 0x1F8;
constexpr uintptr_t kBackgroundVmCount = 0xA0;
constexpr uintptr_t kBackgroundVmPointer = 0x88;
constexpr size_t kBackgroundVmStride = 0x110;
// stage1.std alone contains 343 quads. The old 256 entry limit silently
// skipped the whole VM snapshot, leaving the extra pass with positions that
// the normal pass had already projected.
constexpr size_t kBackgroundVmMax = 1024;
constexpr uintptr_t kGameManagerContextRva = 0xBA73C0;
constexpr uintptr_t kStageTransitionStateRva = 0x3ED010;
constexpr size_t kStageTransitionStateSize = 0x7A0;

constexpr uintptr_t kBulletManagerRva = 0x955410;
constexpr uintptr_t kBulletSlotsOffset = 0x08;
constexpr unsigned int kBulletCount = 640;
constexpr size_t kBulletSize = 0x5D0;
constexpr uintptr_t kBulletVelocity = 0x08;
constexpr uintptr_t kBulletPosition = 0x30;
constexpr uintptr_t kBulletState = 0x44;

constexpr uintptr_t kLaserSlotsRva = 0xA3DC28;
constexpr unsigned int kLaserCount = 64;
constexpr size_t kLaserSize = 0x278;
constexpr uintptr_t kLaserWidth = 0x04;
constexpr uintptr_t kLaserStart = 0x10;
constexpr uintptr_t kLaserEnd = 0x14;
constexpr uintptr_t kLaserAngle = 0x240;
constexpr uintptr_t kLaserActive = 0x254;
constexpr uintptr_t kLaserPosition = 0x258;

constexpr uintptr_t kPlayerRva = 0xBB89F0;
constexpr uintptr_t kPlayerX = 0x7248;
constexpr uintptr_t kPlayerY = 0x724C;
constexpr uintptr_t kPlayerMoveMultiplierX = 0x7228;
constexpr uintptr_t kPlayerMoveMultiplierY = 0x722C;
constexpr uintptr_t kPlayerSpeed = 0x7380;
constexpr uintptr_t kPlayerFocusSpeed = 0x7384;
constexpr uintptr_t kPlayerDiagonal = 0x7388;
constexpr uintptr_t kPlayerFocusDiagonal = 0x738C;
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

constexpr uintptr_t kInputStateRva = 0x955390;
constexpr uintptr_t kReplayManagerRva = 0x955380;
constexpr uintptr_t kReplayNextFrameOffset = 0x30;
constexpr uint32_t kReplayInputMask = 0x3FF;
constexpr size_t kReplayRecordSize = 12;
constexpr uintptr_t kPlayerLeftLevelRva = 0x3EE7F4;
constexpr uintptr_t kPlayerTopLevelRva = 0x3EE7F8;
constexpr uintptr_t kPlayerWidthLevelRva = 0x3EE7FC;
constexpr uintptr_t kPlayerHeightLevelRva = 0x3EE800;
constexpr uintptr_t kPreviousInputStateRva = 0x955394;
constexpr uintptr_t kGameModeRva = 0xBC28AC;
constexpr uintptr_t kAudioStreamRva = 0x3EEA3C;
constexpr uintptr_t kAudioActiveRva = 0x3EEA4C;
constexpr uintptr_t kAudioLoopFlagRva = 0x3EEA4D;
constexpr uintptr_t kAudioLoopPointsRva = 0x3EEA50;
constexpr uintptr_t kAudioPositionRva = 0xA4600;
constexpr uintptr_t kAudioSampleRateRva = 0xA4700;
constexpr uintptr_t kAudioLengthRva = 0xA4CE0;
constexpr uintptr_t kAudioSeekRva = 0xA9660;
constexpr uintptr_t kReplayModeRva = 0x3ED7B8;
constexpr uintptr_t kReplaySpeedBlockedRva = 0x3ED7D1;
constexpr uintptr_t kReplayFastBlockedRva = 0x3ED7CC;
constexpr uintptr_t kUpdateBlockedRva = 0x3ED7D2;
constexpr uintptr_t kRendererBackendRva = 0x7E370C;

constexpr size_t kBulletStateRegionSize = 0xE8810;
constexpr size_t kLaserStateRegionSize = 0xF408;
constexpr uintptr_t kEffectStateRva = 0xA4D030;
constexpr size_t kEffectStateRegionSize = 0x31190;
constexpr uintptr_t kEnemyStateRva = 0xA7E1E0;
constexpr size_t kEnemyStateRegionSize = 0xFF020;
constexpr size_t kPlayerStateRegionSize = 0x9C00;
constexpr uintptr_t kBulletEffectStateRva = 0xB7D368;
constexpr size_t kBulletEffectStateRegionSize = 0x2A000;
constexpr size_t kGameManagerStateRegionSize = 0x11628;
constexpr unsigned int kMaxExtras = 32;

using UpdateChainFunction = char(__fastcall*)(void*);
using MainLoopFunction = int64_t(__fastcall*)(int64_t);
using PresentThunkFunction = int64_t(__fastcall*)();
using ComposeFunction = int64_t(__fastcall*)(void*);
using DrawTaskFunction = int64_t(__fastcall*)(void*);
using FlushTextFunction = int64_t(__fastcall*)(void*, int, int, int, int);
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
uint32_t extra_presentations_total;
uint32_t swapchain_creation_path;
HRESULT swapchain_creation_result;

double presentation_owed;
double last_presentation_rate;
double last_game_fps;

struct MeasuredStep {
	bool known;
	float x;
	float y;
};

struct PlayerShotMotion {
	uint16_t state;
	uint16_t type;
	MeasuredStep draw;
	float last_draw_x;
	float last_draw_y;
	float last_logical_x;
	float last_logical_y;
};

struct LaserMotion {
	bool known;
	float step[6];
	float last[6];
};

unsigned int projected_bullet_count;
unsigned int projected_player_shot_count;

MeasuredStep player_step;
MeasuredStep option_step[2];
float player_last_x;
float player_last_y;
float option_last[2][2];
PlayerShotMotion player_shot_motion[kPlayerShotCount];

LaserMotion laser_motion[kLaserCount];
unsigned int projected_laser_count;
unsigned int laser_angle_jumps;

uint8_t* logic_snapshot;
uint8_t* post_draw_snapshot;
size_t logic_snapshot_size;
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
	uint8_t background[kBackgroundManagerSize];
	uint8_t game[kGameManagerStateRegionSize];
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

struct SlowFrameState {
	bool active;
	bool logic_saved;
	void* fade_context;
	void* transition_context;
	int game_fade;
	uint8_t fade[kFadeDrawStateSize];
	uint8_t transition;
	uint32_t text_cursor;
	uint8_t background[kBackgroundManagerSize];
};

SlowFrameState slow_frame;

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
void* draw_task_context(uintptr_t callback_rva);
bool transition_draw_active();

void clear_game_depth() {
	if (game_base == 0)
		return;
	((ClearDepthFunction)(game_base + kClearDepthRva))(nullptr);
}

void apply_scene_matrices(const uint8_t* matrices) {
	if (game_base == 0 || matrices == nullptr)
		return;
	((SetMatrixFunction)(game_base + kSetViewMatrixRva))(matrices);
	((SetMatrixFunction)(game_base + kSetProjectionMatrixRva))(
		matrices + 0x40);
}

bool hook_matches(uintptr_t rva, const uint8_t* expected, size_t size) {
	return game_base != 0 &&
		memcmp((const void*)(game_base + rva), expected, size) == 0;
}

float bullet_step_scale(uint16_t state) {
	switch (state) {
	case 1: return 1.0f;
	case 2: return 0.5f;
	case 3: return 0.4f;
	case 4: return 1.0f / 3.0f;
	case 5: return 0.5f;
	default: return 0.0f;
	}
}

void advance_bullets(float t) {
	projected_bullet_count = 0;
	uint8_t* manager = (uint8_t*)(game_base + kBulletManagerRva);
	for (unsigned int i = 0; i < kBulletCount; ++i) {
		uint8_t* slot = manager + kBulletSlotsOffset +
			(size_t)i * kBulletSize;
		const uint16_t state = *(const uint16_t*)(slot + kBulletState);
		const float scale = bullet_step_scale(state);
		if (scale == 0.0f)
			continue;
		++projected_bullet_count;
		float* position = (float*)(slot + kBulletPosition);
		const float* velocity = (const float*)(slot + kBulletVelocity);
		position[0] += velocity[0] * scale * t;
		position[1] += velocity[1] * scale * t;
		position[2] += velocity[2] * scale * t;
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

float wrap_angle_step(float step) {
	if (step > 3.1415927f)
		step -= 6.2831855f;
	if (step < -3.1415927f)
		step += 6.2831855f;
	return step;
}

void measure_lasers() {
	laser_angle_jumps = 0;
	uint8_t* slots = (uint8_t*)(game_base + kLaserSlotsRva);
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
			step[2] = wrap_angle_step(step[2]);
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
	uint8_t* slots = (uint8_t*)(game_base + kLaserSlotsRva);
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

void measure_step(MeasuredStep* motion, float current_x, float current_y,
	float* last_x, float* last_y, float max_step) {
	if (!motion->known) {
		motion->known = true;
		motion->x = 0.0f;
		motion->y = 0.0f;
	} else {
		float step_x = current_x - *last_x;
		float step_y = current_y - *last_y;
		if (fabsf(step_x) > max_step || fabsf(step_y) > max_step) {
			step_x = 0.0f;
			step_y = 0.0f;
		}
		motion->x = step_x;
		motion->y = step_y;
	}
	*last_x = current_x;
	*last_y = current_y;
}

void measure_player_and_shots() {
	uint8_t* player = (uint8_t*)(game_base + kPlayerRva);
	const float player_x = *(const float*)(player + kPlayerX);
	const float player_y = *(const float*)(player + kPlayerY);
	measure_step(&player_step, player_x, player_y,
		&player_last_x, &player_last_y, kPlayerMaxStep);

	for (unsigned int option = 0; option < 2; ++option) {
		const uintptr_t offset = option == 0
			? kPlayerOption0 : kPlayerOption1;
		const float x = *(const float*)(player + offset);
		const float y = *(const float*)(player + offset + 4);
		measure_step(&option_step[option], x, y,
			&option_last[option][0], &option_last[option][1],
			kPlayerMaxStep);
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
		if (motion.state != state || motion.type != type ||
			fabsf(logical[0] - motion.last_logical_x) >
				kPlayerShotMaxStep ||
			fabsf(logical[1] - motion.last_logical_y) >
				kPlayerShotMaxStep) {
			motion.draw.known = false;
			motion.draw.x = 0.0f;
			motion.draw.y = 0.0f;
		}
		motion.state = state;
		motion.type = type;
		const float* draw =
			(const float*)(shot + kPlayerShotDrawPosition);
		measure_step(&motion.draw, draw[0], draw[1],
			&motion.last_draw_x, &motion.last_draw_y,
			kPlayerShotMaxStep);
		// The draw position is the measured field; logical position is
		// only used for slot-reuse detection.
		motion.last_logical_x = logical[0];
		motion.last_logical_y = logical[1];
	}
}

void reset_player_measurements() {
	memset(&player_step, 0, sizeof(player_step));
	memset(option_step, 0, sizeof(option_step));
	memset(player_shot_motion, 0, sizeof(player_shot_motion));
}

// Replay records are 12-byte {frame, input, previous}; the manager's +0x30 field is
// the next frame to process. Use the record that covers it, not the live keyboard.
bool replay_next_input(uint32_t* input) {
	uint8_t* manager =
		*(uint8_t* const*)(game_base + kReplayManagerRva);
	if (manager == nullptr)
		return false;
	uint32_t* record = *(uint32_t**)manager;
	if (record == nullptr)
		return false;
	const uint32_t frame =
		*(const uint32_t*)(manager + kReplayNextFrameOffset);
	while (frame >= record[3])
		record = (uint32_t*)((uint8_t*)record + kReplayRecordSize);
	*input = record[1] & kReplayInputMask;
	return true;
}

bool replay_predicted_player_step(PlayerInterpolation::Step* step) {
	uint32_t input;
	if (!replay_next_input(&input))
		return false;
	const PlayerInterpolation::Controls controls =
		PlayerInterpolation::StandardControls(input, 0x04);
	const uint8_t* player = (const uint8_t*)(game_base + kPlayerRva);
	*step = PlayerInterpolation::FromSpeeds(
		controls.direction, controls.focus,
		*(const float*)(player + kPlayerSpeed),
		*(const float*)(player + kPlayerFocusSpeed),
		*(const float*)(player + kPlayerDiagonal),
		*(const float*)(player + kPlayerFocusDiagonal));
	step->x *= *(const float*)(player + kPlayerMoveMultiplierX);
	step->y *= *(const float*)(player + kPlayerMoveMultiplierY);
	const float min_x =
		*(const float*)(game_base + kPlayerLeftLevelRva);
	const float min_y =
		*(const float*)(game_base + kPlayerTopLevelRva);
	const float max_x = min_x +
		*(const float*)(game_base + kPlayerWidthLevelRva);
	const float max_y = min_y +
		*(const float*)(game_base + kPlayerHeightLevelRva);
	PlayerInterpolation::ClampStep(
		*(const float*)(player + kPlayerX),
		*(const float*)(player + kPlayerY),
		min_x, max_x, min_y, max_y, step);
	return true;
}

void advance_player_and_options(float t) {
	uint8_t* player = (uint8_t*)(game_base + kPlayerRva);
	PlayerInterpolation::Step predicted = { player_step.x, player_step.y };
	if (*(const uint8_t*)(game_base + kReplayModeRva) != 0 &&
		current_frame_updates == 1 && !replay_slow_active) {
		PlayerInterpolation::Step replay_step;
		if (replay_predicted_player_step(&replay_step))
			predicted = replay_step;
	}
	const float extra_x = (predicted.x - player_step.x) * t;
	const float extra_y = (predicted.y - player_step.y) * t;
	*(float*)(player + kPlayerX) += predicted.x * t;
	*(float*)(player + kPlayerY) += predicted.y * t;
	for (unsigned int option = 0; option < 2; ++option) {
		const uintptr_t offset = option == 0
			? kPlayerOption0 : kPlayerOption1;
		*(float*)(player + offset) +=
			option_step[option].x * t + extra_x;
		*(float*)(player + offset + 4) +=
			option_step[option].y * t + extra_y;
	}
}

void advance_player_shots(float t) {
	projected_player_shot_count = 0;
	uint8_t* shots = (uint8_t*)(game_base + kPlayerRva + kPlayerShots);
	for (unsigned int i = 0; i < kPlayerShotCount; ++i) {
		uint8_t* shot = shots + (size_t)i * kPlayerShotSize;
		if (*(const uint16_t*)(shot + kPlayerShotState) == 0)
			continue;
		const PlayerShotMotion& motion = player_shot_motion[i];
		float* draw = (float*)(shot + kPlayerShotDrawPosition);
		draw[0] += motion.draw.x * t;
		draw[1] += motion.draw.y * t;
		++projected_player_shot_count;
	}
}

bool ensure_snapshot() {
	if (logic_snapshot != nullptr && post_draw_snapshot != nullptr)
		return true;
	logic_snapshot_size = kBulletStateRegionSize +
		kLaserStateRegionSize + kPlayerStateRegionSize +
		kBulletEffectStateRegionSize + kEffectStateRegionSize +
		kEnemyStateRegionSize + kGameManagerStateRegionSize;
	if (logic_snapshot == nullptr) {
		logic_snapshot = (uint8_t*)VirtualAlloc(nullptr,
			logic_snapshot_size, MEM_COMMIT | MEM_RESERVE,
			PAGE_READWRITE);
	}
	if (post_draw_snapshot == nullptr) {
		post_draw_snapshot = (uint8_t*)VirtualAlloc(nullptr,
			logic_snapshot_size, MEM_COMMIT | MEM_RESERVE,
			PAGE_READWRITE);
	}
	return logic_snapshot != nullptr && post_draw_snapshot != nullptr;
}

// The draw tasks change the draw area, camera matrices and draw screen. An extra pass has to
// begin with the state the normal pass began with, not with what its last task left behind.
void capture_scene_state() {
	scene_state.draw_origin =
		*(const uint64_t*)(game_base + kDrawOriginRva);
	scene_state.draw_width =
		*(const uint32_t*)(game_base + kDrawWidthRva);
	scene_state.draw_height =
		*(const uint64_t*)(game_base + kDrawHeightRva);
	scene_state.draw_depth =
		*(const uint32_t*)(game_base + kDrawDepthRva);
	scene_state.draw_screen = get_draw_screen_original();
	scene_state.text_cursor =
		*(const uint32_t*)(game_base + kAsciiTextCursorRva);
	memcpy(scene_state.matrices,
		(const void*)(game_base + kSceneMatricesRva),
		kSceneMatricesSize);
	memcpy(scene_state.background,
		(const void*)(game_base + kBackgroundManagerRva),
		kBackgroundManagerSize);
	memcpy(scene_state.game,
		(const void*)(game_base + kGameManagerContextRva),
		kGameManagerStateRegionSize);
	const uint32_t background_vm_count =
		*(const uint32_t*)(game_base + kBackgroundManagerRva +
			kBackgroundVmCount);
	scene_state.background_vm_pointer =
		*(void**)(game_base + kBackgroundManagerRva +
			kBackgroundVmPointer);
	scene_state.background_vm_size = 0;
	if (scene_state.background_vm_pointer != nullptr &&
		background_vm_count <= kBackgroundVmMax) {
		scene_state.background_vm_size =
			(size_t)background_vm_count * kBackgroundVmStride;
		memcpy(scene_state.background_vms,
			scene_state.background_vm_pointer,
			scene_state.background_vm_size);
	}
	memcpy(scene_state.transition,
		(const void*)(game_base + kStageTransitionStateRva),
		kStageTransitionStateSize);
	scene_state.fade_context = draw_task_context(kFadeDrawCallbackRva);
	if (scene_state.fade_context != nullptr) {
		memcpy(scene_state.fade, scene_state.fade_context,
			kFadeManagerSize);
	}
	scene_state.valid = true;
}

void restore_scene_state() {
	if (!scene_state.valid)
		return;
	*(uint64_t*)(game_base + kDrawOriginRva) = scene_state.draw_origin;
	*(uint32_t*)(game_base + kDrawWidthRva) = scene_state.draw_width;
	*(uint64_t*)(game_base + kDrawHeightRva) = scene_state.draw_height;
	*(uint32_t*)(game_base + kDrawDepthRva) = scene_state.draw_depth;
	set_draw_screen_original(scene_state.draw_screen);
	*(uint32_t*)(game_base + kAsciiTextCursorRva) =
		scene_state.text_cursor;
	memcpy((void*)(game_base + kSceneMatricesRva),
		scene_state.matrices, kSceneMatricesSize);
	memcpy((void*)(game_base + kBackgroundManagerRva),
		scene_state.background, kBackgroundManagerSize);
	memcpy((void*)(game_base + kGameManagerContextRva),
		scene_state.game, kGameManagerStateRegionSize);
	if (scene_state.background_vm_pointer != nullptr &&
		scene_state.background_vm_size != 0 &&
		*(void**)(game_base + kBackgroundManagerRva +
			kBackgroundVmPointer) ==
			scene_state.background_vm_pointer) {
		memcpy(scene_state.background_vm_pointer,
			scene_state.background_vms,
			scene_state.background_vm_size);
	}
	memcpy((void*)(game_base + kStageTransitionStateRva),
		scene_state.transition, kStageTransitionStateSize);
	if (scene_state.fade_context != nullptr) {
		memcpy(scene_state.fade_context, scene_state.fade,
			kFadeManagerSize);
	}
	((ResetDrawStateFunction)(game_base + kResetDrawStateRva))();
	apply_scene_matrices(scene_state.matrices);
}

void forget_anm_cache() {
	uint8_t* anm = *(uint8_t**)(game_base + kAsciiManagerRva);
	if (anm == nullptr)
		return;
	*(int*)(anm + kAnmCurrentTexture) = -1;
	*(uint8_t*)(anm + kAnmBlendMode) = 0xFF;
	*(uint8_t*)(anm + kAnmColorOp) = 0xFF;
	*(uint8_t*)(anm + kAnmRenderMode) = 0xFF;
	*(uint8_t*)(anm + kAnmFocusFlag) = 0xFF;
	*(void**)(anm + kAnmCurrentSprite) = nullptr;
}

void save_snapshot(uint8_t* destination) {
	size_t offset = 0;
	memcpy(destination + offset,
		(const void*)(game_base + kBulletManagerRva),
		kBulletStateRegionSize);
	offset += kBulletStateRegionSize;
	memcpy(destination + offset,
		(const void*)(game_base + kLaserSlotsRva),
		kLaserStateRegionSize);
	offset += kLaserStateRegionSize;
	memcpy(destination + offset,
		(const void*)(game_base + kPlayerRva),
		kPlayerStateRegionSize);
	offset += kPlayerStateRegionSize;
	memcpy(destination + offset,
		(const void*)(game_base + kBulletEffectStateRva),
		kBulletEffectStateRegionSize);
	offset += kBulletEffectStateRegionSize;
	memcpy(destination + offset,
		(const void*)(game_base + kEffectStateRva),
		kEffectStateRegionSize);
	offset += kEffectStateRegionSize;
	memcpy(destination + offset,
		(const void*)(game_base + kEnemyStateRva),
		kEnemyStateRegionSize);
	offset += kEnemyStateRegionSize;
	memcpy(destination + offset,
		(const void*)(game_base + kGameManagerContextRva),
		kGameManagerStateRegionSize);
}

void restore_snapshot(const uint8_t* source) {
	size_t offset = 0;
	memcpy((void*)(game_base + kBulletManagerRva),
		source + offset, kBulletStateRegionSize);
	offset += kBulletStateRegionSize;
	memcpy((void*)(game_base + kLaserSlotsRva),
		source + offset, kLaserStateRegionSize);
	offset += kLaserStateRegionSize;
	memcpy((void*)(game_base + kPlayerRva),
		source + offset, kPlayerStateRegionSize);
	offset += kPlayerStateRegionSize;
	memcpy((void*)(game_base + kBulletEffectStateRva),
		source + offset, kBulletEffectStateRegionSize);
	offset += kBulletEffectStateRegionSize;
	memcpy((void*)(game_base + kEffectStateRva),
		source + offset, kEffectStateRegionSize);
	offset += kEffectStateRegionSize;
	memcpy((void*)(game_base + kEnemyStateRva),
		source + offset, kEnemyStateRegionSize);
	offset += kEnemyStateRegionSize;
	memcpy((void*)(game_base + kGameManagerContextRva),
		source + offset, kGameManagerStateRegionSize);
}

void* draw_task_context(uintptr_t callback_rva) {
	uint8_t* task = (uint8_t*)(game_base + kDrawTaskRootRva);
	while (task != nullptr) {
		if (*(uintptr_t*)(task + 0x08) == game_base + callback_rva)
			return *(void**)(task + 0x38);
		task = *(uint8_t**)(task + 0x28);
	}
	return nullptr;
}

bool transition_draw_active() {
	void* fade_context = draw_task_context(kFadeDrawCallbackRva);
	if (fade_context != nullptr &&
		*(const int*)((const uint8_t*)fade_context + 0x30) != 0)
		return true;
	void* transition_context =
		draw_task_context(kStageTransitionDrawCallbackRva);
	return transition_context != nullptr &&
		*(const uint8_t*)((const uint8_t*)transition_context + 1980) != 0;
}

// A slow replay frame skips the update chain, so the main loop's reset camera and the
// draw tasks' own state changes would otherwise leak into the next real update.
void capture_slow_frame_state() {
	if (!slow_frame.active)
		return;
	slow_frame.logic_saved = ensure_snapshot();
	if (slow_frame.logic_saved)
		save_snapshot(logic_snapshot);
	slow_frame.game_fade =
		*(const int*)(game_base + kGameManagerContextRva);
	slow_frame.text_cursor =
		*(const uint32_t*)(game_base + kAsciiTextCursorRva);
	memcpy(slow_frame.background,
		(const void*)(game_base + kBackgroundManagerRva),
		kBackgroundManagerSize);
	slow_frame.fade_context =
		draw_task_context(kFadeDrawCallbackRva);
	if (slow_frame.fade_context != nullptr) {
		memcpy(slow_frame.fade, slow_frame.fade_context,
			kFadeDrawStateSize);
	}
	slow_frame.transition_context =
		draw_task_context(kStageTransitionDrawCallbackRva);
	if (slow_frame.transition_context != nullptr) {
		slow_frame.transition =
			*(uint8_t*)((uint8_t*)slow_frame.transition_context + 1980);
	}
}

void restore_slow_frame_state() {
	if (!slow_frame.active)
		return;
	if (slow_frame.logic_saved)
		restore_snapshot(logic_snapshot);
	*(int*)(game_base + kGameManagerContextRva) = slow_frame.game_fade;
	*(uint32_t*)(game_base + kAsciiTextCursorRva) =
		slow_frame.text_cursor;
	memcpy((void*)(game_base + kBackgroundManagerRva),
		slow_frame.background, kBackgroundManagerSize);
	if (slow_frame.fade_context != nullptr) {
		memcpy(slow_frame.fade_context, slow_frame.fade,
			kFadeDrawStateSize);
	}
	if (slow_frame.transition_context != nullptr) {
		*(uint8_t*)((uint8_t*)slow_frame.transition_context + 1980) =
			slow_frame.transition;
	}
}

void end_slow_frame_guard() {
	slow_frame.active = false;
	slow_frame.logic_saved = false;
}

void prepare_slow_frame_draw() {
	restore_scene_state();
	if (frame_draw_state_valid) {
		((RestoreDrawStateFunction)(game_base + kRestoreDrawStateRva))(
			frame_draw_state);
		apply_scene_matrices(scene_state.matrices);
	}
	if (!slow_frame.active) {
		slow_frame.active = true;
		capture_slow_frame_state();
	} else {
		restore_slow_frame_state();
	}
	forget_anm_cache();
	clear_game_depth();
	d3d11_clear_current_depth();
}

double interpolation_present_rate() {
	double rate = 0.0;
	if (X64Config::InterpolationFPS != 0) {
		rate = (double)X64Config::InterpolationFPS;
	} else {
		int multiplier = X64Config::Interpolation;
		if (multiplier == 1 || multiplier < 0) {
			const UINT display = Limiter::DisplayRefresh();
			const UINT logic = (UINT)(Limiter::game_fps + 0.5);
			if (display == 0 || logic == 0)
				return 0.0;
			multiplier = (int)(display / logic);
		}
		if (multiplier < 2)
			return 0.0;
		rate = Limiter::game_fps * (double)multiplier;
	}
	return rate;
}

bool interpolation_eligible() {
	if (X64Config::Interpolation == 0 && X64Config::InterpolationFPS == 0)
		return false;
	if (transition_draw_active())
		return false;
	// Replay slowdown deliberately skips logic updates, but its presentation
	// cadence must stay at the display rate. Duplicate the last logic state
	// on those frames instead of dropping to one presentation per update.
	if (current_frame_updates == 0 && !replay_slow_active)
		return false;
	if (current_frame_updates > 1)
		return false;
	if (*(const uint8_t*)(game_base + kUpdateBlockedRva) != 0)
		return false;
	return interpolation_present_rate() > Limiter::game_fps;
}

bool replay_slow_requested() {
	if (!Config::ReplaySpeedControl)
		return false;
	if (*(const uint8_t*)(game_base + kReplayModeRva) == 0 ||
		*(const uint8_t*)(game_base + kReplaySpeedBlockedRva) != 0 ||
		*(const uint8_t*)(game_base + kReplayFastBlockedRva) != 0 ||
		*(const uint32_t*)(game_base + kGameModeRva) != 2 ||
		*(const uint8_t*)(game_base + kUpdateBlockedRva) != 0) {
		return false;
	}
	if (transition_draw_active())
		return false;
	const uint32_t input =
		*(const uint32_t*)(game_base + kInputStateRva);
	if ((input & 0x8000) != 0)
		return false;
	return (physical_input_state & 0x04) != 0;
}

void begin_replay_slow() {
	replay_slow_stream = *(const int*)(game_base + kAudioStreamRva);
	replay_slow_bgm_start = replay_slow_stream >= 0 &&
		*(const uint8_t*)(game_base + kAudioActiveRva) != 0
		? ((AudioPositionFunction)(game_base + kAudioPositionRva))(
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
	const int stream = *(const int*)(game_base + kAudioStreamRva);
	if (stream == replay_slow_stream) {
		if (stream >= 0 &&
			*(const uint8_t*)(game_base + kAudioActiveRva) != 0 &&
			replay_slow_bgm_start < 0) {
			const int64_t position =
				((AudioPositionFunction)(game_base +
					kAudioPositionRva))(stream);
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
		*(const uint8_t*)(game_base + kAudioActiveRva) != 0
		? ((AudioPositionFunction)(game_base + kAudioPositionRva))(stream)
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
				kAudioSampleRateRva))(replay_slow_stream);
		if (sample_rate <= 0)
			sample_rate = 44100;
		const int64_t bytes_per_frame = sample_rate / 60;
		const int64_t position =
			((AudioPositionFunction)(game_base + kAudioPositionRva))(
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
				*(const uint8_t*)(game_base + kAudioLoopFlagRva) != 0;
			if (looping) {
				const int64_t loop_start =
					*(const int64_t*)(game_base + kAudioLoopPointsRva);
				const int64_t loop_end = *(const int64_t*)(
					game_base + kAudioLoopPointsRva + sizeof(int64_t));
				if (loop_end > loop_start) {
					const int64_t loop_length = loop_end - loop_start;
					while (target >= loop_end)
						target -= loop_length;
				}
			} else {
				const int64_t length =
					((AudioLengthFunction)(game_base +
						kAudioLengthRva))(replay_slow_stream);
				if (length > 0 && target >= length)
					target = -1;
			}
			if (target >= 0) {
				((AudioSeekFunction)(game_base + kAudioSeekRva))(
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

unsigned int next_extra_presentations(LARGE_INTEGER& spacing) {
	InterpolationDiag::BeginFrame();
	spacing.QuadPart = 0;
	const double rate = interpolation_present_rate();
	if (!interpolation_eligible() || rate <= Limiter::game_fps) {
		presentation_owed = 0.0;
		return 0;
	}
	if (rate != last_presentation_rate ||
		Limiter::game_fps != last_game_fps) {
		presentation_owed = 0.0;
		last_presentation_rate = rate;
		last_game_fps = Limiter::game_fps;
	}
	presentation_owed += rate / Limiter::game_fps - 1.0;
	unsigned int extras = 0;
	while (presentation_owed >= 1.0 - 1e-9 && extras < kMaxExtras) {
		presentation_owed -= 1.0;
		++extras;
	}
	if (presentation_owed < 0.0)
		presentation_owed = 0.0;
	else if (extras == kMaxExtras && presentation_owed >= 1.0)
		presentation_owed = 0.0;
	if (extras == 0)
		return 0;
	spacing.QuadPart = Limiter::FrameWait().QuadPart /
		(LONGLONG)(extras + 1);
	return spacing.QuadPart > 0 ? extras : 0;
}

void flush_draw_text() {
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

bool render_draw_tasks() {
	const uintptr_t game_draw_callback =
		game_base + kGameDrawCallbackRva;
	uint8_t* task = (uint8_t*)(game_base + kDrawTaskRootRva);
	while (task != nullptr) {
		DrawTaskFunction callback =
			*(DrawTaskFunction*)(task + 0x08);
		uint8_t* next = *(uint8_t**)(task + 0x28);
		if (callback != nullptr) {
			int* fade = nullptr;
			int fade_after = 0;
			uint8_t fade_draw_state[kFadeDrawStateSize] = {};
			bool have_fade_draw_state = false;
			uint8_t transition_state = 0;
			bool have_transition_state = false;
			if ((uintptr_t)callback == game_draw_callback) {
				fade = (int*)(*(void**)(task + 0x38));
				fade_after = fade[0];
				const int target = fade[17792];
				const int before = target != 0
					? (fade_after > 0 ? fade_after - 1 : 0)
					: (fade_after != 0 ? fade_after + 1 : 0);
				fade[0] = before;
			}
			if ((uintptr_t)callback ==
				game_base + kFadeDrawCallbackRva) {
				memcpy(fade_draw_state, *(void**)(task + 0x38),
					kFadeDrawStateSize);
				have_fade_draw_state = true;
			}
			if ((uintptr_t)callback ==
				game_base + kStageTransitionDrawCallbackRva) {
				transition_state =
					*(uint8_t*)((uint8_t*)*(void**)(task + 0x38) +
						1980);
				have_transition_state = true;
			}
			int64_t result = 0;
			do {
				result = callback(*(void**)(task + 0x38));
			} while (result == 2);
			flush_draw_text();
			if (fade != nullptr)
				fade[0] = fade_after;
			if (have_fade_draw_state)
				memcpy(*(void**)(task + 0x38), fade_draw_state,
					kFadeDrawStateSize);
			if (have_transition_state)
				*(uint8_t*)((uint8_t*)*(void**)(task + 0x38) + 1980) =
					transition_state;
			if (result >= 3 && result <= 5)
				return false;
		}
		task = next;
	}
	return true;
}

void run_extra_presentations() {
	if (!d3d11_modules_loaded())
		return;
	LARGE_INTEGER spacing;
	const unsigned int extras = next_extra_presentations(spacing);
	if (extras == 0)
		return;
	if (!ensure_snapshot()) {
		printf("TH06C: interpolation snapshot allocation failed\n");
		return;
	}

	uint8_t* anm = *(uint8_t**)(game_base + kAsciiManagerRva);
	uint8_t normal_draw_state[kDrawStateSize] = {};
	static SceneState normal_scene;
	const bool have_normal_draw_state = anm != nullptr;
	if (have_normal_draw_state) {
		normal_scene.draw_origin =
			*(const uint64_t*)(game_base + kDrawOriginRva);
		normal_scene.draw_width =
			*(const uint32_t*)(game_base + kDrawWidthRva);
		normal_scene.draw_height =
			*(const uint64_t*)(game_base + kDrawHeightRva);
		normal_scene.draw_depth =
			*(const uint32_t*)(game_base + kDrawDepthRva);
		normal_scene.draw_screen = get_draw_screen_original();
		normal_scene.text_cursor =
			*(const uint32_t*)(game_base + kAsciiTextCursorRva);
		memcpy(normal_scene.matrices,
			(const void*)(game_base + kSceneMatricesRva),
			kSceneMatricesSize);
		memcpy(normal_scene.background,
			(const void*)(game_base + kBackgroundManagerRva),
			kBackgroundManagerSize);
		memcpy(normal_scene.game,
			(const void*)(game_base + kGameManagerContextRva),
			kGameManagerStateRegionSize);
		const uint32_t background_vm_count =
			*(const uint32_t*)(game_base + kBackgroundManagerRva +
				kBackgroundVmCount);
		normal_scene.background_vm_pointer =
			*(void**)(game_base + kBackgroundManagerRva +
				kBackgroundVmPointer);
		normal_scene.background_vm_size = 0;
		if (normal_scene.background_vm_pointer != nullptr &&
			background_vm_count <= kBackgroundVmMax) {
			normal_scene.background_vm_size =
				(size_t)background_vm_count * kBackgroundVmStride;
			memcpy(normal_scene.background_vms,
				normal_scene.background_vm_pointer,
				normal_scene.background_vm_size);
		}
		memcpy(normal_scene.transition,
			(const void*)(game_base + kStageTransitionStateRva),
			kStageTransitionStateSize);
		normal_scene.fade_context =
			draw_task_context(kFadeDrawCallbackRva);
		if (normal_scene.fade_context != nullptr) {
			memcpy(normal_scene.fade, normal_scene.fade_context,
				kFadeManagerSize);
		}
		((SaveDrawStateFunction)(game_base + kSaveDrawStateRva))(
			normal_draw_state, (char)*(anm + kAnmFocusFlag));
	}
	save_snapshot(post_draw_snapshot);
	LARGE_INTEGER base;
	QueryPerformanceCounter(&base);
	const LARGE_INTEGER frame_wait = Limiter::FrameWait();
	LARGE_INTEGER deadline;
	deadline.QuadPart = base.QuadPart + frame_wait.QuadPart;
	const bool has_deadline = frame_wait.QuadPart > 0;

	for (unsigned int k = 1; k <= extras; ++k) {
		LARGE_INTEGER target;
		target.QuadPart = base.QuadPart +
			spacing.QuadPart * (LONGLONG)k;
		if (has_deadline && target.QuadPart > deadline.QuadPart)
			continue;
		Limiter::WaitUntil(target);
		restore_snapshot(logic_snapshot);
		restore_scene_state();
		if (frame_draw_state_valid) {
			((RestoreDrawStateFunction)(game_base + kRestoreDrawStateRva))(
				frame_draw_state);
			apply_scene_matrices(scene_state.matrices);
		}
		clear_game_depth();
		const float t = (float)k / (float)(extras + 1);
		if (!replay_slow_active &&
			X64Config::InterpolateBulletsAndLasers) {
			advance_bullets(t);
			advance_lasers(t);
		}
		if (!replay_slow_active &&
			X64Config::InterpolatePlayerBody)
			advance_player_and_options(t);
		if (!replay_slow_active &&
			X64Config::InterpolatePlayerShots)
			advance_player_shots(t);
		InterpolationDiag::Report(
			!replay_slow_active && X64Config::InterpolatePlayerBody ? 1u : 0u,
			!replay_slow_active && X64Config::InterpolatePlayerBody &&
				*(const uint8_t*)(game_base + kPlayerRva + kPlayerOptionsVisible) != 0 &&
				(*(const uint8_t*)(game_base + kPlayerRva + kPlayerState) == 0 ||
				 *(const uint8_t*)(game_base + kPlayerRva + kPlayerState) == 3)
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

		forget_anm_cache();
		d3d11_clear_current_depth();
		extra_render_active = true;
		const bool rendered = render_draw_tasks();
		if (!rendered) {
			extra_render_active = false;
			restore_snapshot(logic_snapshot);
			break;
		}
		compose_original((void*)(game_base + kDwUserRva));
		present_thunk_original();
		extra_render_active = false;
		restore_snapshot(logic_snapshot);
		++extra_presentations_total;
	}
	restore_snapshot(post_draw_snapshot);
	if (have_normal_draw_state) {
		*(uint64_t*)(game_base + kDrawOriginRva) =
			normal_scene.draw_origin;
		*(uint32_t*)(game_base + kDrawWidthRva) =
			normal_scene.draw_width;
		*(uint64_t*)(game_base + kDrawHeightRva) =
			normal_scene.draw_height;
		*(uint32_t*)(game_base + kDrawDepthRva) =
			normal_scene.draw_depth;
		set_draw_screen_original(normal_scene.draw_screen);
		*(uint32_t*)(game_base + kAsciiTextCursorRva) =
			normal_scene.text_cursor;
		memcpy((void*)(game_base + kSceneMatricesRva), normal_scene.matrices,
			kSceneMatricesSize);
		memcpy((void*)(game_base + kBackgroundManagerRva),
			normal_scene.background, kBackgroundManagerSize);
		memcpy((void*)(game_base + kGameManagerContextRva),
			normal_scene.game, kGameManagerStateRegionSize);
		if (normal_scene.background_vm_pointer != nullptr &&
			normal_scene.background_vm_size != 0 &&
			*(void**)(game_base + kBackgroundManagerRva +
				kBackgroundVmPointer) ==
				normal_scene.background_vm_pointer) {
			memcpy(normal_scene.background_vm_pointer,
				normal_scene.background_vms,
				normal_scene.background_vm_size);
		}
		memcpy((void*)(game_base + kStageTransitionStateRva),
			normal_scene.transition, kStageTransitionStateSize);
		if (normal_scene.fade_context != nullptr) {
			memcpy(normal_scene.fade_context, normal_scene.fade,
				kFadeManagerSize);
		}
		apply_scene_matrices(normal_scene.matrices);
		((RestoreDrawStateFunction)(game_base +
			kRestoreDrawStateRva))(normal_draw_state);
		forget_anm_cache();
	}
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

	const uint8_t* player = (const uint8_t*)(game_base + kPlayerRva);
	const uint32_t input =
		*(const uint32_t*)(game_base + kInputStateRva);
	const uint32_t previous =
		*(const uint32_t*)(game_base + kPreviousInputStateRva);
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
		*(const uint32_t*)(game_base + kRendererBackendRva),
		swapchain_creation_path, (unsigned long)swapchain_creation_result,
		d3d11_swapchain_is_flip_discard() ? 1 : 0,
		d3d11_swapchain_is_windowed() ? 1 : 0,
		d3d11_swapchain_allows_tearing() ? 1 : 0);
	d3d11_write_diagnostics(file);
	fprintf(file,
		"frame %u: updates %u, logic fps %.2f, display %uHz, "
		"rate %.3f, extras total %u, owed %.3f, eligible %d\n",
		frame_number, current_frame_updates, Limiter::game_fps,
		Limiter::DisplayRefresh(), interpolation_present_rate(),
		extra_presentations_total,
		presentation_owed, interpolation_eligible() ? 1 : 0);
	fprintf(file, "input 0x%08lX, previous 0x%08lX, mode %u, blocked %u\n",
		(unsigned long)input, (unsigned long)previous,
		*(const uint32_t*)(game_base + kGameModeRva),
		(unsigned int)*(const uint8_t*)(game_base + kUpdateBlockedRva));
	fprintf(file, "physical input 0x%08lX, scene state %d\n",
		(unsigned long)physical_input_state, scene_state.valid ? 1 : 0);
	fprintf(file, "replay mode %u, speed blocked %u, fast blocked %u\n",
		(unsigned int)*(const uint8_t*)(game_base + kReplayModeRva),
		(unsigned int)*(const uint8_t*)(game_base +
			kReplaySpeedBlockedRva),
		(unsigned int)*(const uint8_t*)(game_base +
			kReplayFastBlockedRva));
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
			((AudioPositionFunction)(game_base + kAudioPositionRva))(
				replay_slow_stream);
		const int64_t sample_rate =
			((AudioSampleRateFunction)(game_base +
				kAudioSampleRateRva))(replay_slow_stream);
		fprintf(file, "bgm position %lld, sample rate %lld\n",
			(long long)position, (long long)sample_rate);
	} else {
		fprintf(file, "bgm position -, sample rate -\n");
	}
	fprintf(file, "slow draw guard %d, logic saved %d\n",
		slow_frame.active ? 1 : 0, slow_frame.logic_saved ? 1 : 0);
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
		player_step.x, player_step.y);
	fprintf(file, "options: %.3f,%.3f step %.4f,%.4f; "
		"%.3f,%.3f step %.4f,%.4f\n",
		*(const float*)(player + kPlayerOption0),
		*(const float*)(player + kPlayerOption0 + 4),
		option_step[0].x, option_step[0].y,
		*(const float*)(player + kPlayerOption1),
		*(const float*)(player + kPlayerOption1 + 4),
		option_step[1].x, option_step[1].y);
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
		if (*(const uint8_t*)(game_base + kLaserSlotsRva +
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
		if (replay_slow_skip_counter % divisor != 0) {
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
	end_slow_frame_guard();
	++logic_updates_this_frame;
	const char result = update_chain_original(chain);
	if (result == 0) {
		uint8_t* anm = *(uint8_t**)(game_base + kAsciiManagerRva);
		if (anm != nullptr) {
			((SaveDrawStateFunction)(game_base + kSaveDrawStateRva))(
				frame_draw_state, (char)*(anm + kAnmFocusFlag));
			frame_draw_state_valid = true;
		}
		capture_scene_state();
		if (ensure_snapshot())
			save_snapshot(logic_snapshot);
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
		*(uint32_t*)(game_base + kInputStateRva) = 0;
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
	Limiter::MarkFrameWorkEnd();
	if (extra_render_active)
		return result;

	current_frame_updates = logic_updates_this_frame;
	logic_updates_this_frame = 0;
	const uint32_t input =
		*(const uint32_t*)(game_base + kInputStateRva);
	const bool replay_fast =
		*(const uint8_t*)(game_base + kReplayModeRva) != 0 &&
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
	run_extra_presentations();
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
			const UINT refresh = d3d11_fullscreen_refresh_override(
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
		const UINT refresh = d3d11_fullscreen_refresh_override(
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

bool install_hooks() {
	static const uint8_t update_expected[] = {
		0x40, 0x57, 0x41, 0x56, 0x48, 0x83, 0xEC, 0x28,
	};
	static const uint8_t limiter_expected[] = {
		0xFF, 0x15, 0x6A, 0xCF, 0xB9, 0x00,
	};
	static const uint8_t main_loop_expected[] = {
		0xE8, 0x74, 0x92, 0xFF, 0xFF,
	};
	static const uint8_t present_expected[] = {
		0xE8, 0xB0, 0xFA, 0x04, 0x00,
	};
	static const uint8_t swapchain_expected[] = {
		0x48, 0x83, 0xEC, 0x48, 0x4C, 0x8B, 0xD9,
	};
	static const uint8_t legacy_swapchain_expected[] = {
		0xE8, 0x6E, 0xD6, 0x01, 0x00,
	};
	static const uint8_t replay_fast_expected[] = {
		0x83, 0xFB, 0x07,
	};
	static const uint8_t input_update_expected[] = {
		0xE8, 0xB7, 0x76, 0xFB, 0xFF,
	};
	if (!hook_matches(kUpdateChainRva, update_expected,
			sizeof(update_expected)) ||
		!hook_matches(kInlineLimiterRva, limiter_expected,
			sizeof(limiter_expected)) ||
		!hook_matches(kMainLoopCallRva, main_loop_expected,
			sizeof(main_loop_expected)) ||
		!hook_matches(kPresentCallRva, present_expected,
			sizeof(present_expected)) ||
		!hook_matches(kInputUpdateCallRva, input_update_expected,
			sizeof(input_update_expected)) ||
		!hook_matches(kCreateSwapChainForHwndRva, swapchain_expected,
			sizeof(swapchain_expected)) ||
		!hook_matches(kReplayFastLimitRva - 2, replay_fast_expected,
			sizeof(replay_fast_expected))) {
		printf("TH06C: hook prologue mismatch\n");
		return false;
	}

	compose_original = (ComposeFunction)(game_base + kComposeRva);
	main_loop_original = (MainLoopFunction)(game_base + kMainLoopRva);
	present_thunk_original =
		(PresentThunkFunction)(game_base + kPresentThunkRva);
	get_draw_screen_original =
		(GetDrawScreenFunction)(game_base + kGetDrawScreenRva);
	set_draw_screen_original =
		(SetDrawScreenFunction)(game_base + kSetDrawScreenRva);
	input_update_original =
		(InputUpdateFunction)(game_base + kInputUpdateRva);
	update_chain_original = (UpdateChainFunction)install_x64_detour(
		(void*)(game_base + kUpdateChainRva), (void*)&update_chain_hook,
		sizeof(update_expected));
	patch_jmp((void*)(game_base + kInlineLimiterRva),
		(void*)(game_base + kNativeFpsRva));
	inline_limiter_patched = true;
	patch_call((void*)(game_base + kMainLoopCallRva),
		(void*)&main_loop_hook);
	main_loop_hook_installed = true;
	patch_call((void*)(game_base + kPresentCallRva),
		(void*)&present_call_hook);
	present_call_hook_installed = true;
	patch_call((void*)(game_base + kInputUpdateCallRva),
		(void*)&input_update_hook);
	input_update_hook_installed = true;
	create_swapchain_original =
		(CreateSwapChainForHwndFunction)install_x64_detour(
			(void*)(game_base + kCreateSwapChainForHwndRva),
			(void*)&create_swapchain_hook,
			sizeof(swapchain_expected));
	if (!d3d11_install_screen_change_hook(
			game_base + kScreenChangeModeRva)) {
		printf("TH06C: screen mode change at RVA 0x%llX does not match\n",
			(unsigned long long)kScreenChangeModeRva);
	}
	if (hook_matches(kLegacySwapChainCallRva, legacy_swapchain_expected,
			sizeof(legacy_swapchain_expected))) {
		legacy_create_swapchain_original =
			(CreateSwapChainFunction)(game_base + kLegacySwapChainRva);
		patch_call((void*)(game_base + kLegacySwapChainCallRva),
			(void*)&legacy_create_swapchain_hook);
		legacy_swapchain_hook_installed = true;
	}
	apply_replay_fast_rate();

	update_chain_hook_installed = update_chain_original != nullptr;
	swapchain_hook_installed = create_swapchain_original != nullptr;
	legacy_swapchain_hook_installed =
		legacy_create_swapchain_original != nullptr;
	return update_chain_hook_installed && inline_limiter_patched &&
		main_loop_hook_installed && present_call_hook_installed &&
		input_update_hook_installed &&
		(swapchain_hook_installed || legacy_swapchain_hook_installed);
}

void apply_replay_fast_rate() {
	if (game_base == 0)
		return;
	uint8_t limit = (uint8_t)(X64Config::ReplayFastRate - 1);
	patch_bytes((void*)(game_base + kReplayFastLimitRva),
		&limit, sizeof(limit));
}
}

void th06c_install_patches() {
	if (installed)
		return;
	installed = true;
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

FPSTarget th06c_replay_callback() {
	return FPSTarget::Game;
}

void th06c_apply_replay_fast_rate() {
	apply_replay_fast_rate();
}
