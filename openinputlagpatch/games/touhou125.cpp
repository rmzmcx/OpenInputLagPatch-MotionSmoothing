// Touhou 12.5: Double Spoiler v1.00a

#include <stdio.h>
#include <string.h>
#include <Windows.h>
#include <TlHelp32.h>
#include "patch_util.h"
#include "limiter.h"
#include "frame_interpolation/interpolation_manager.h"
#include "d3d9_hook.h"
#include "config.h"
#include "overlay.h"
#include "pixel_snapping.h"
#include "touhou125.h"
#include "touhou125_render.h"
#include "frame_interpolation/player_interpolation.h"

using namespace Touhou125;

CReplayManager** CReplayManager::InstancePtr = (CReplayManager**)0x004B68CC;

// ---------------------------------------------------------------------------
// Frame interpolation, stage 0: extra presentations
// ---------------------------------------------------------------------------
//
// The main loop selects one of three frame functions:
//
//   0x44E2FE -> sub_44ED10
//   0x44E31B -> sub_44F310
//   0x44E327 -> sub_44F0D0
//
// All three first submit the previous sprite queue, set up the current camera and
// viewport, then run the update walk sub_461870. When their frame divider lets
// them draw, they run the same block:
//
//   BeginScene
//   sub_458E90       clear the sprite queue
//   [0x4D1660] = 0xFF
//   sub_429FA0       prepare the render context (EDI = 0x4D0CD0)
//   sub_4619D0       draw the object walk at [0x4D0C50]+0x3C
//   sub_458ED0       submit the sprite queue (ESI = [0x4D0CB4])
//   SetTexture(0, NULL)
//   EndScene
//
// The three draw calls are 0x44EE1E, 0x44F231 and 0x44F3D9. sub_4619D0 has no
// other callers. The three presents are the five-byte device loads at 0x44F02A,
// 0x44F296 and 0x44F4B7; each is followed by the same 16-byte argument setup.
//
// The frame tails call sub_44F540 before Present. That function consumes the
// snapshot request and writes snapshot\th###.bmp. An extra presentation never
// calls a frame tail, so it cannot consume that request a second time.

IDirect3DDevice9* th125_device() {
	IDirect3DDevice9* device = *(IDirect3DDevice9**)0x004D0CD8;
	if (device != nullptr)
		return device;
	return d3d9_hooked_device();
}

static void** const th125_player_manager = (void**)0x004B68C8;

static const size_t th125_player_camera = 0x2484;
static const size_t th125_player_camera_state = 0x00;

bool th125_frame_ready;

unsigned int th125_render_calls;
static unsigned int th125_present_calls;
unsigned int th125_extra_presentations;

// Bit 0 and bit 2 make the update and object draw tasks hold their picture.
// They are an object-motion condition, not a reason to stop presenting frames.
static bool th125_objects_held() {
	void* scene = *(void**)0x004B6898;
	if (scene != nullptr) {
		const DWORD flags = *(DWORD*)((char*)scene + 0x60);
		if (((flags | (flags >> 2)) & 1) != 0)
			return true;
	}

	unsigned char* player = (unsigned char*)*th125_player_manager;
	if (player == nullptr)
		return false;
	const DWORD photo_state =
		*(DWORD*)(player + th125_player_camera + th125_player_camera_state);
	return photo_state == 2 || photo_state == 3;
}

// The scene raises bit 4 while its pause menu is up.
static bool th125_paused() {
	void* scene = *(void**)0x004B6898;
	return scene != nullptr && (*(DWORD*)((char*)scene + 0x60) & 0x10) != 0;
}

// ---------------------------------------------------------------------------
// Frame interpolation, stage 1: project the enemy bullets forward
// ---------------------------------------------------------------------------
//
// sub_407710 allocates one 0x4FC0DC byte manager at [0x4B677C]. Its pool starts
// at manager+0x64 and holds 2001 objects of 0xA34 bytes. The update task
// sub_408950 runs sub_408740, which walks the first 2000 slots and threads every
// active bullet onto one of six layer lists at manager+0x14, using bullet+0x518
// as the link. The draw task sub_408980 walks those same six lists through
// sub_408880, so this is the set that actually reaches the sprite queue.
//
// The movement in sub_407900 adds velocity +0x4D0/+0x4D4/+0x4D8 to position
// +0x4C4/+0x4C8/+0x4CC. State +0x512 chooses the step: 1 moves a full frame,
// 2, 3 and 5 move half a frame, and the other states do not move. The global
// 0x4B5308 scales all of those steps. The game renders once every
// byte_4D0EB6 + 1 updates, so an extra presentation advances by that many
// updates times its fractional position in the rendered frame.
//
// sub_408880 copies the position into the sprite fields +0x434/+0x438/+0x43C
// and queues the animation object at bullet+0x08. Restoring the position after
// the render is therefore enough to leave the game's own next update untouched.

static void** const th125_bullet_manager = (void**)0x004B677C;
static float* const th125_bullet_time_scale = (float*)0x004B5308;
static unsigned char* const th125_frames_per_render = (unsigned char*)0x004D0EB6;
static const size_t th125_bullet_list_heads = 0x14;
static const size_t th125_bullet_columns = 6;
static const size_t th125_bullet_next = 0x518;
static const size_t th125_bullet_position = 0x4C4;
static const size_t th125_bullet_velocity = 0x4D0;
static const size_t th125_bullet_state = 0x512;
static const size_t th125_bullets_max = 2000;
static const float th125_bullet_fast_speed = 16.0f;

static unsigned int th125_bullets_in_play;
static unsigned int th125_bullets_projected;
static unsigned int th125_bullets_fast_excluded;

struct Th125SavedBullet {
	void* bullet;
	float position[3];
};

static Th125SavedBullet th125_saved_bullets[th125_bullets_max];
static size_t th125_saved_bullets_count;

static float th125_bullet_step_factor(unsigned short state) {
	switch (state) {
	case 1:
		return 1.0f;
	case 2:
	case 3:
	case 5:
		return 0.5f;
	default:
		return 0.0f;
	}
}

static void th125_bullets_advance(float t) {
	th125_saved_bullets_count = 0;
	th125_bullets_in_play = 0;
	th125_bullets_projected = 0;
	th125_bullets_fast_excluded = 0;

	unsigned char* manager = (unsigned char*)*th125_bullet_manager;
	if (manager == nullptr || th125_objects_held())
		return;

	unsigned int frames_per_render = *th125_frames_per_render;
	if (frames_per_render > 2)
		frames_per_render = 2;

	const float step = t * (float)(frames_per_render + 1) * *th125_bullet_time_scale;
	for (size_t column = 0; column < th125_bullet_columns; ++column) {
		unsigned char* bullet =
			*(unsigned char**)(manager + th125_bullet_list_heads + column * sizeof(void*));
		for (size_t guard = 0; bullet != nullptr && guard < th125_bullets_max; ++guard) {
			unsigned char* next = *(unsigned char**)(bullet + th125_bullet_next);
			++th125_bullets_in_play;

			const unsigned short state = *(unsigned short*)(bullet + th125_bullet_state);
			const float factor = th125_bullet_step_factor(state);
			if (factor > 0.0f && th125_saved_bullets_count < th125_bullets_max) {
				float* position = (float*)(bullet + th125_bullet_position);
				const float* velocity = (const float*)(bullet + th125_bullet_velocity);

				// TH12.5-ONLY SPECIAL CASE.
				// Ex-4's special bullet already skips collision frames at 60 FPS. Interpolating
				// it turns those discrete jumps into an unreadable continuous sweep. This speed
				// limit is a workaround for that scene in Double Spoiler only. Do not copy it to
				// another game.
				const float speed_squared =
					velocity[0] * velocity[0] +
					velocity[1] * velocity[1] +
					velocity[2] * velocity[2];
				if (speed_squared > th125_bullet_fast_speed * th125_bullet_fast_speed) {
					++th125_bullets_fast_excluded;
					bullet = next;
					continue;
				}

				Th125SavedBullet& saved = th125_saved_bullets[th125_saved_bullets_count++];
				saved.bullet = bullet;
				for (int axis = 0; axis < 3; ++axis) {
					saved.position[axis] = position[axis];
					position[axis] += velocity[axis] * step * factor;
				}
				++th125_bullets_projected;
			}
			bullet = next;
		}
	}
}

static void th125_bullets_undo() {
	for (size_t i = 0; i < th125_saved_bullets_count; ++i) {
		const Th125SavedBullet& saved = th125_saved_bullets[i];
		float* position = (float*)((char*)saved.bullet + th125_bullet_position);
		for (int axis = 0; axis < 3; ++axis)
			position[axis] = saved.position[axis];
	}
	th125_saved_bullets_count = 0;
}

// sub_437260 updates the player's 0x1414-byte camera/viewfinder subobject at
// player+0x2484. The four child Anm objects start at +0x48, +0x504, +0x9C0 and
// +0xE7C in that subobject; sub_45B920 reads their drawn position from +0x438.
// The crosshair/photo-frame centre is camera+0x13CC, which is player+0x3850.
// The player body's draw source is the logic position at +0x5F8/+0x5FC/+0x600.
//
// These have no common velocity, so each visible point is measured once per
// rendered game frame. The extra render moves those exact draw sources and puts
// them back before the sprite queue is submitted.
static const size_t th125_player_body_position = 0x5F8;
static const size_t th125_player_crosshair_position = th125_player_camera + 0x13CC;
static const size_t th125_sprite_draw_position = 0x438;
static const size_t th125_camera_sprite_objects[] = {
	0x48,
	0x504,
	0x9C0,
	0xE7C,
};
static const size_t th125_player_motion_points =
	2 + sizeof(th125_camera_sprite_objects) / sizeof(th125_camera_sprite_objects[0]);

struct Th125PlayerMotion {
	DWORD frame;
	float last[3];
	float step[3];
};

static Th125PlayerMotion th125_player_motion[th125_player_motion_points];
static unsigned char* th125_player_motion_object;
static DWORD th125_player_motion_frame = 1;
static bool th125_player_motion_ready;
static bool th125_player_motion_active;
static unsigned int th125_player_points_projected;
static unsigned int th125_player_points_projected_last;

static float* th125_player_motion_source(unsigned char* player, size_t point) {
	if (point == 0)
		return (float*)(player + th125_player_body_position);
	if (point == 1)
		return (float*)(player + th125_player_crosshair_position);
	const size_t object = th125_camera_sprite_objects[point - 2];
	return (float*)(player + th125_player_camera + object + th125_sprite_draw_position);
}

void th125_player_measure() {
	unsigned char* player = (unsigned char*)*th125_player_manager;
	++th125_player_motion_frame;
	th125_player_motion_active = false;

	if (player == nullptr) {
		th125_player_motion_ready = false;
		th125_player_motion_object = nullptr;
		return;
	}

	const bool same_player = th125_player_motion_ready &&
		th125_player_motion_object == player;
	const bool allow_motion = same_player && !th125_objects_held();
	for (size_t point = 0; point < th125_player_motion_points; ++point) {
		Th125PlayerMotion& motion = th125_player_motion[point];
		const float* position = th125_player_motion_source(player, point);
		if (allow_motion && motion.frame + 1 == th125_player_motion_frame) {
			for (int axis = 0; axis < 3; ++axis) {
				const float delta = position[axis] - motion.last[axis];
				motion.step[axis] =
					delta > -64.0f && delta < 64.0f ? delta : 0.0f;
			}
		} else {
			for (int axis = 0; axis < 3; ++axis)
				motion.step[axis] = 0.0f;
		}
		for (int axis = 0; axis < 3; ++axis)
			motion.last[axis] = position[axis];
		motion.frame = th125_player_motion_frame;
		if (motion.step[0] != 0.0f || motion.step[1] != 0.0f ||
			motion.step[2] != 0.0f) {
			th125_player_motion_active = true;
		}
	}

	th125_player_motion_object = player;
	th125_player_motion_ready = true;
}

static PlayerInterpolation::Step th125_player_predicted_step() {
	PlayerInterpolation::Step step = { 0.0f, 0.0f };
	unsigned char* player = (unsigned char*)*th125_player_manager;
	if (player == nullptr || th125_objects_held())
		return step;

	unsigned int fresh_input;
	if (*CReplayManager::InstancePtr != nullptr &&
		(*CReplayManager::InstancePtr)->mode == 1) {
		const unsigned char* manager = *(unsigned char* const*)0x004B68CC;
		const int stage = manager == nullptr ? -1 : *(const int*)(manager + 0x1CA8);
		const unsigned char* stage_data =
			manager != nullptr && stage >= 0 && stage < 140
				? manager + 0x8E8 + stage * 0x24
				: nullptr;
		const unsigned char* header = stage_data == nullptr
			? nullptr
			: *(const unsigned char* const*)(stage_data + 0x10);
		const unsigned short* next =
			stage_data == nullptr || header == nullptr ||
			*(const int*)(stage_data + 0x14) >= *(const int*)(header + 4)
				? nullptr
				: *(const unsigned short* const*)(stage_data + 4);
		if (next != nullptr) {
			fresh_input = *next;
		} else {
			fresh_input = *(const unsigned short*)0x004D8FB8;
		}
	} else {
		fresh_input = ((unsigned short(__cdecl*)())0x004629E0)();
	}
	const PlayerInterpolation::Controls after = {
		PlayerInterpolation::StandardDirection(fresh_input, 8, 0x10, 0x20, 0x40),
		(fresh_input & 4) != 0,
	};

	step = PlayerInterpolation::FromSpeeds(after.direction, after.focus,
		*(const int*)(player + 1548), *(const int*)(player + 1552),
		*(const int*)(player + 1556), *(const int*)(player + 1560));
	if (after.focus && (fresh_input & 1) != 0) {
		step.x *= 0.22f;
		step.y *= 0.22f;
	}
	const float scale = *(const float*)(player + 14456) * *(const float*)0x004B5308 / 128.0f;
	step.x *= scale;
	step.y *= scale;
	const float* position = (const float*)(player + th125_player_body_position);
	PlayerInterpolation::ClampStep(position[0], position[1], -184.0f, 184.0f, 32.0f, 432.0f,
		&step);
	return step;
}

struct Th125ProjectedPlayerPoint {
	float* position;
	float saved[3];
};

static Th125ProjectedPlayerPoint
	th125_projected_player[th125_player_motion_points];

static void th125_player_advance(float t) {
	th125_player_points_projected = 0;
	th125_player_points_projected_last = 0;
	unsigned char* player = (unsigned char*)*th125_player_manager;
	if (!Config::InterpolatePlayerBody || !th125_player_motion_ready ||
		player == nullptr || player != th125_player_motion_object ||
		th125_objects_held()) {
		return;
	}
	const PlayerInterpolation::Step predicted = th125_player_predicted_step();
	const float extra_x = predicted.x - th125_player_motion[0].step[0];
	const float extra_y = predicted.y - th125_player_motion[0].step[1];

	for (size_t point = 0; point < th125_player_motion_points; ++point) {
		const Th125PlayerMotion& motion = th125_player_motion[point];
		if (motion.frame != th125_player_motion_frame)
			continue;
		Th125ProjectedPlayerPoint& projected =
			th125_projected_player[th125_player_points_projected++];
		projected.position = th125_player_motion_source(player, point);
		for (int axis = 0; axis < 3; ++axis) {
			projected.saved[axis] = projected.position[axis];
			float delta = motion.step[axis];
			if (axis == 0) {
				if (point == 0)
					delta = predicted.x;
				else
					delta += extra_x;
			} else if (axis == 1) {
				if (point == 0)
					delta = predicted.y;
				else
					delta += extra_y;
			}
			projected.position[axis] += delta * t;
		}
	}
	th125_player_points_projected_last = th125_player_points_projected;
}

static void th125_player_undo() {
	for (unsigned int i = 0; i < th125_player_points_projected; ++i) {
		const Th125ProjectedPlayerPoint& projected = th125_projected_player[i];
		for (int axis = 0; axis < 3; ++axis)
			projected.position[axis] = projected.saved[axis];
	}
	th125_player_points_projected = 0;
}

// ---------------------------------------------------------------------------
// Frame interpolation, stage 3: straight and infinite lasers
// ---------------------------------------------------------------------------
//
// [0x4B68A4] is the 0x494-byte LaserDataInf manager allocated by sub_420170.
// Its active list head is at +0x18; each object links to the next at +0x08.
// sub_4203E0 skips status +0x0C == 1 and otherwise calls vtable +0x0C.
//
// The three concrete classes are LaserLineInf (0xFB4 bytes), LaserInfiniteInf
// (0xFD8) and LaserCurveInf (0xFF8). The first two draw from their position
// +0x50, angle +0x68 and the scales already prepared on their body Anm. Their
// update methods also advance lifetime, collision and segment generation, so
// those methods stay in the game's logic frame. Extra frames measure and move
// only the visible position, angle and scale fields.
static void** const th125_laser_manager = (void**)0x004B68A4;
static const size_t th125_laser_list_head = 0x18;
static const size_t th125_laser_next = 0x08;
static const size_t th125_laser_status = 0x0C;
static const size_t th125_laser_position = 0x50;
static const size_t th125_laser_angle = 0x68;
static const size_t th125_laser_line_scale = 0x67C;
static const size_t th125_laser_line_flags = 0xAC0;
static const size_t th125_laser_infinite_scale = 0x6A0;
static const size_t th125_laser_infinite_flags = 0xAE4;
static const size_t th125_lasers_max = 256;
static void* const th125_laser_line_vtable = (void*)0x0049EF0C;
static void* const th125_laser_infinite_vtable = (void*)0x0049EFCC;
static void* const th125_laser_curve_vtable = (void*)0x0049EF6C;

enum Th125LaserKind {
	Th125LaserNone,
	Th125LaserLine,
	Th125LaserInfinite,
	Th125LaserCurve,
};

struct Th125LaserVisual {
	float* position;
	float* angle;
	float* scale;
	DWORD* flags;
};

static Th125LaserKind th125_laser_kind(const void* object) {
	const void* vtable = *(const void**)object;
	if (vtable == th125_laser_line_vtable)
		return Th125LaserLine;
	if (vtable == th125_laser_infinite_vtable)
		return Th125LaserInfinite;
	if (vtable == th125_laser_curve_vtable)
		return Th125LaserCurve;
	return Th125LaserNone;
}

static Th125LaserVisual th125_laser_visual(void* object, Th125LaserKind kind) {
	Th125LaserVisual visual = {};
	visual.position = (float*)((char*)object + th125_laser_position);
	visual.angle = (float*)((char*)object + th125_laser_angle);
	if (kind == Th125LaserLine) {
		visual.scale = (float*)((char*)object + th125_laser_line_scale);
		visual.flags = (DWORD*)((char*)object + th125_laser_line_flags);
	} else if (kind == Th125LaserInfinite) {
		visual.scale = (float*)((char*)object + th125_laser_infinite_scale);
		visual.flags = (DWORD*)((char*)object + th125_laser_infinite_flags);
	}
	return visual;
}

struct Th125LaserMotion {
	void* object;
	Th125LaserKind kind;
	DWORD frame;
	float step_position[3];
	float step_angle;
	float step_scale[2];
	bool active;
};

struct Th125LaserSample {
	void* object;
	Th125LaserKind kind;
	float position[3];
	float angle;
	float scale[2];
};

static Th125LaserMotion th125_laser_motion[th125_lasers_max];
static size_t th125_laser_motion_count;
static void* th125_laser_motion_manager;
static DWORD th125_laser_motion_frame = 1;
static DWORD th125_laser_previous_frame;
static Th125LaserSample th125_laser_current_samples[th125_lasers_max];
static Th125LaserSample th125_laser_previous_samples[th125_lasers_max];
static size_t th125_laser_current_sample_count;
static size_t th125_laser_previous_sample_count;
static unsigned int th125_lasers_in_play;
static unsigned int th125_lasers_line_in_play;
static unsigned int th125_lasers_infinite_in_play;
static unsigned int th125_lasers_curve_ignored;
static unsigned int th125_laser_motion_matched_last;
static unsigned int th125_laser_motion_ordinal_last;
static unsigned int th125_laser_motion_new_last;
static unsigned int th125_laser_motion_zero_last;
static float th125_laser_position_delta_max;
static float th125_laser_angle_delta_max;
static float th125_laser_scale_delta_max;

struct Th125ProjectedLaser {
	Th125LaserVisual visual;
	float saved_position[3];
	float saved_angle;
	float saved_scale[2];
	DWORD saved_flags;
};

static Th125ProjectedLaser th125_projected_lasers[th125_lasers_max];
static size_t th125_projected_lasers_count;
static unsigned int th125_lasers_line_projected;
static unsigned int th125_lasers_infinite_projected;

static float th125_bounded_delta(float current, float previous, float limit) {
	const float delta = current - previous;
	if (delta != delta || delta > limit || delta < -limit)
		return 0.0f;
	return delta;
}

static float th125_angle_delta(float current, float previous) {
	const float pi = 3.14159265358979323846f;
	const float tau = 6.28318530717958647692f;
	float delta = current - previous;
	while (delta > pi)
		delta -= tau;
	while (delta < -pi)
		delta += tau;
	if (delta > 1.57079632679489661923f ||
		delta < -1.57079632679489661923f) {
		return 0.0f;
	}
	return delta;
}

static void th125_add_laser_motion(const Th125LaserSample& current,
	const Th125LaserSample& previous, bool allow_motion) {
	if (th125_laser_motion_count >= th125_lasers_max)
		return;
	Th125LaserMotion& motion =
		th125_laser_motion[th125_laser_motion_count++];
	motion = {};
	motion.object = current.object;
	motion.kind = current.kind;
	motion.frame = th125_laser_motion_frame;
	for (int axis = 0; axis < 3; ++axis) {
		const float delta = current.position[axis] - previous.position[axis];
		const float magnitude = delta < 0.0f ? -delta : delta;
		if (magnitude > th125_laser_position_delta_max)
			th125_laser_position_delta_max = magnitude;
		motion.step_position[axis] = allow_motion
			? th125_bounded_delta(
				current.position[axis], previous.position[axis], 64.0f)
			: 0.0f;
	}
	const float raw_angle_delta = current.angle - previous.angle;
	const float raw_angle_magnitude =
		raw_angle_delta < 0.0f ? -raw_angle_delta : raw_angle_delta;
	if (raw_angle_magnitude > th125_laser_angle_delta_max)
		th125_laser_angle_delta_max = raw_angle_magnitude;
	motion.step_angle = allow_motion
		? th125_angle_delta(current.angle, previous.angle)
		: 0.0f;
	for (int axis = 0; axis < 2; ++axis) {
		const float delta = current.scale[axis] - previous.scale[axis];
		const float magnitude = delta < 0.0f ? -delta : delta;
		if (magnitude > th125_laser_scale_delta_max)
			th125_laser_scale_delta_max = magnitude;
		motion.step_scale[axis] = allow_motion
			? th125_bounded_delta(current.scale[axis], previous.scale[axis], 4.0f)
			: 0.0f;
	}
	motion.active =
		motion.step_position[0] != 0.0f ||
		motion.step_position[1] != 0.0f ||
		motion.step_position[2] != 0.0f ||
		motion.step_angle != 0.0f ||
		motion.step_scale[0] != 0.0f ||
		motion.step_scale[1] != 0.0f;
	if (!motion.active)
		++th125_laser_motion_zero_last;
}

void th125_lasers_measure() {
	++th125_laser_motion_frame;
	th125_lasers_in_play = 0;
	th125_lasers_line_in_play = 0;
	th125_lasers_infinite_in_play = 0;
	th125_lasers_curve_ignored = 0;
	th125_laser_motion_matched_last = 0;
	th125_laser_motion_ordinal_last = 0;
	th125_laser_motion_new_last = 0;
	th125_laser_motion_zero_last = 0;
	th125_laser_motion_count = 0;
	th125_laser_current_sample_count = 0;

	void* manager = *th125_laser_manager;
	if (manager != th125_laser_motion_manager) {
		th125_laser_motion_manager = manager;
		th125_laser_previous_sample_count = 0;
		th125_laser_previous_frame = 0;
	}
	if (manager == nullptr)
		return;

	const bool allow_motion = !th125_objects_held();
	void* object = *(void**)((char*)manager + th125_laser_list_head);
	for (size_t guard = 0; object != nullptr && guard < th125_lasers_max; ++guard) {
		void* next = *(void**)((char*)object + th125_laser_next);
		if (*(DWORD*)((char*)object + th125_laser_status) != 1) {
			const Th125LaserKind kind = th125_laser_kind(object);
			if (kind == Th125LaserCurve) {
				++th125_lasers_curve_ignored;
			} else if (kind != Th125LaserNone) {
				++th125_lasers_in_play;
				if (kind == Th125LaserLine)
					++th125_lasers_line_in_play;
				else
					++th125_lasers_infinite_in_play;

				Th125LaserVisual visual = th125_laser_visual(object, kind);
				Th125LaserSample& sample =
					th125_laser_current_samples[th125_laser_current_sample_count++];
				sample = {};
				sample.object = object;
				sample.kind = kind;
				for (int axis = 0; axis < 3; ++axis)
					sample.position[axis] = visual.position[axis];
				sample.angle = *visual.angle;
				for (int axis = 0; axis < 2; ++axis)
					sample.scale[axis] = visual.scale[axis];
			}
		}
		object = next;
	}

	const bool consecutive =
		th125_laser_previous_frame != 0 &&
		th125_laser_previous_frame + 1 == th125_laser_motion_frame;
	bool previous_used[th125_lasers_max] = {};
	bool current_moved[th125_lasers_max] = {};
	if (consecutive) {
		for (size_t current = 0;
			current < th125_laser_current_sample_count; ++current) {
			for (size_t previous = 0;
				previous < th125_laser_previous_sample_count; ++previous) {
				if (previous_used[previous])
					continue;
				const Th125LaserSample& old =
					th125_laser_previous_samples[previous];
				if (old.object != th125_laser_current_samples[current].object ||
					old.kind != th125_laser_current_samples[current].kind) {
					continue;
				}
				previous_used[previous] = true;
				current_moved[current] = true;
				++th125_laser_motion_matched_last;
				th125_add_laser_motion(
					th125_laser_current_samples[current], old, allow_motion);
				break;
			}
		}

		if (th125_laser_previous_sample_count ==
			th125_laser_current_sample_count) {
			size_t previous = 0;
			for (size_t current = 0;
				current < th125_laser_current_sample_count; ++current) {
				if (current_moved[current])
					continue;
				while (previous < th125_laser_previous_sample_count &&
					previous_used[previous]) {
					++previous;
				}
				if (previous >= th125_laser_previous_sample_count)
					break;
				previous_used[previous] = true;
				current_moved[current] = true;
				++th125_laser_motion_ordinal_last;
				th125_add_laser_motion(
					th125_laser_current_samples[current],
					th125_laser_previous_samples[previous], allow_motion);
			}
		}
	}
	for (size_t i = 0; i < th125_laser_current_sample_count; ++i) {
		if (!current_moved[i])
			++th125_laser_motion_new_last;
	}
	memcpy(th125_laser_previous_samples, th125_laser_current_samples,
		th125_laser_current_sample_count * sizeof(Th125LaserSample));
	th125_laser_previous_sample_count = th125_laser_current_sample_count;
	th125_laser_previous_frame = th125_laser_motion_frame;
}

static Th125LaserMotion* th125_find_laser_motion(
	void* object, Th125LaserKind kind) {
	for (size_t i = 0; i < th125_laser_motion_count; ++i) {
		Th125LaserMotion& motion = th125_laser_motion[i];
		if (motion.object == object && motion.kind == kind &&
			motion.frame == th125_laser_motion_frame) {
			return &motion;
		}
	}
	return nullptr;
}

static void th125_lasers_advance(float t) {
	th125_projected_lasers_count = 0;
	th125_lasers_line_projected = 0;
	th125_lasers_infinite_projected = 0;
	void* manager = *th125_laser_manager;
	if (!Config::InterpolateBulletsAndLasers || manager == nullptr ||
		manager != th125_laser_motion_manager || th125_objects_held()) {
		return;
	}

	void* object = *(void**)((char*)manager + th125_laser_list_head);
	for (size_t guard = 0; object != nullptr && guard < th125_lasers_max; ++guard) {
		void* next = *(void**)((char*)object + th125_laser_next);
		if (*(DWORD*)((char*)object + th125_laser_status) != 1 &&
			th125_projected_lasers_count < th125_lasers_max) {
			const Th125LaserKind kind = th125_laser_kind(object);
			if (kind == Th125LaserLine || kind == Th125LaserInfinite) {
				Th125LaserMotion* motion = th125_find_laser_motion(object, kind);
				if (motion != nullptr && motion->active) {
					Th125ProjectedLaser& projected =
						th125_projected_lasers[th125_projected_lasers_count++];
					projected.visual = th125_laser_visual(object, kind);
					for (int axis = 0; axis < 3; ++axis) {
						projected.saved_position[axis] = projected.visual.position[axis];
						projected.visual.position[axis] +=
							motion->step_position[axis] * t;
					}
					projected.saved_angle = *projected.visual.angle;
					*projected.visual.angle += motion->step_angle * t;
					for (int axis = 0; axis < 2; ++axis) {
						projected.saved_scale[axis] = projected.visual.scale[axis];
						projected.visual.scale[axis] += motion->step_scale[axis] * t;
					}
					projected.saved_flags = *projected.visual.flags;
					*projected.visual.flags |= 0x0C;
					if (kind == Th125LaserLine)
						++th125_lasers_line_projected;
					else
						++th125_lasers_infinite_projected;
				}
			}
		}
		object = next;
	}
}

static void th125_lasers_undo() {
	for (size_t i = 0; i < th125_projected_lasers_count; ++i) {
		const Th125ProjectedLaser& projected = th125_projected_lasers[i];
		for (int axis = 0; axis < 3; ++axis)
			projected.visual.position[axis] = projected.saved_position[axis];
		*projected.visual.angle = projected.saved_angle;
		for (int axis = 0; axis < 2; ++axis)
			projected.visual.scale[axis] = projected.saved_scale[axis];
		*projected.visual.flags = projected.saved_flags;
	}
	th125_projected_lasers_count = 0;
}

static LARGE_INTEGER th125_perf_freq;

// Set by th125_install_bullet_pixel_snapping (defined further down): 4 when the four frndint were
// replaced, -1 when a site did not match. Only the dump reads it.
static int th125_pixel_snapping_patched;

void th125_diag_dump() {
	wchar_t path[1024] = {};
	if (!GetModuleFileNameW(NULL, path, MAX_PATH))
		return;
	wchar_t* slash = wcsrchr(path, L'\\');
	if (slash)
		slash[1] = L'\0';
	wcscat_s(path, L"oilp_diag.txt");

	FILE* file = nullptr;
	if (_wfopen_s(&file, path, L"w") != 0 || file == nullptr)
		return;

	const unsigned int count = InterpolationDiag::HistorySize();

	fprintf(file, "oilp frame interpolation diagnostics\n");
	fprintf(file, "logic frame rate: %.2f, configured presentation rate: %.2f\n",
		Limiter::game_fps, Limiter::PresentRate());
	fprintf(file, "frames recorded: %u\n", count);
	fprintf(file, "draw calls: %u, present calls: %u, extra presentations: %u\n",
		th125_render_calls, th125_present_calls, th125_extra_presentations);
	unsigned char* stage = *(unsigned char**)0x004B6784;
	if (stage != nullptr) {
		fprintf(file,
			"stage state: %d, cursor %d, file %d, ecl %d/%d, flags 0x%08x\n",
			*(int*)(stage + 0x30), *(int*)(stage + 0x3C),
			*(int*)(stage + 0x114), *(int*)(stage + 0x1EC),
			*(int*)(stage + 0x1F0), *(DWORD*)(stage + 0x794));
	} else {
		fprintf(file, "stage state: no stage object\n");
	}
	unsigned char* bullet_manager = *(unsigned char**)0x004B677C;
	fprintf(file, "managers: bullet 0x%08x (%d active), ecl 0x%08x, items 0x%08x, player 0x%08x\n",
		*(DWORD*)0x004B677C, bullet_manager != nullptr ? *(int*)(bullet_manager + 0x5C) : 0,
		*(DWORD*)0x004B678C, *(DWORD*)0x004B68A0, *(DWORD*)0x004B68C8);
	fprintf(file, "scene/input: mode %d, flags 0x%08x, input 0x%08x/0x%08x/0x%08x\n",
		*(int*)0x004D1228, *(DWORD*)0x004D1260,
		*(DWORD*)0x004D8DAC, *(DWORD*)0x004D8DA8,
		*(DWORD*)0x004D8DB0);
	fprintf(file,
		"bullets: %u in play, %u projected forward, %u speed >16 excluded "
		"(th12.5 special case)\n",
		th125_bullets_in_play, th125_bullets_projected,
		th125_bullets_fast_excluded);
	// The conditional path is installed when the draw and floor call sites hold their jumps.
	fprintf(file, "pixel snapping: conditional bullet path %d, draw at 0x458850 holds %02X, "
				  "floor call at 0x4591D1 holds %02X\n",
		th125_pixel_snapping_patched, *(unsigned char*)0x00458850, *(unsigned char*)0x004591D1);
	unsigned char* player = (unsigned char*)*th125_player_manager;
	const int photo_state = player != nullptr
		? *(int*)(player + th125_player_camera + th125_player_camera_state)
		: -1;
	fprintf(file,
		"player: photo state %d, motion record %s, %u of %u point(s) projected; "
		"player shots not present\n",
		photo_state, th125_player_motion_active ? "active" : "idle",
		th125_player_points_projected_last, (unsigned int)th125_player_motion_points);
	fprintf(file,
		"lasers: %u straight, %u infinite in play; last extra projected "
		"%u straight and %u infinite; %u curve(s) ignored\n",
		th125_lasers_line_in_play, th125_lasers_infinite_in_play,
		th125_lasers_line_projected, th125_lasers_infinite_projected,
		th125_lasers_curve_ignored);
	fprintf(file,
		"laser motion sample: %u pointer matched, %u ordinal matched, %u new, %u zero; "
		"max |position| %.3f, |angle| %.3f, |scale| %.3f\n",
		th125_laser_motion_matched_last, th125_laser_motion_ordinal_last,
		th125_laser_motion_new_last, th125_laser_motion_zero_last,
		th125_laser_position_delta_max, th125_laser_angle_delta_max,
		th125_laser_scale_delta_max);
	fprintf(file, "object hold: %s\n", th125_objects_held() ? "yes" : "no");
	th125_draw_diagnostics(file);

	double presents = 0.0;
	double first = 0.0;
	double last = 0.0;
	for (unsigned int i = 0; i < count; ++i) {
		const auto& frame = InterpolationDiag::HistoryFrame(i);
		fprintf(file, "frame %4u: %u present(s)", i, frame.presents);
		for (unsigned int p = 0; p < frame.presents && p < InterpolationDiag::MaxTimes; ++p) {
			fprintf(file, " [%u] %.2fms", p,
				(double)(frame.present_time[p].QuadPart - frame.base.QuadPart) * 1000.0 /
					(double)th125_perf_freq.QuadPart);
		}
		fprintf(file, "\n");
		presents += frame.presents;
		if (i == 0)
			first = (double)frame.base.QuadPart;
		last = (double)frame.base.QuadPart;
	}
	if (last > first) {
		fprintf(file, "average: %.3f presents per frame, %.1f presentations per second\n",
			presents / (double)count,
			presents * (double)th125_perf_freq.QuadPart / (last - first));
	}

	fclose(file);
	printf("Wrote oilp_diag.txt\n");
}

void th125_project(float t) {
	if (Config::InterpolateBulletsAndLasers)
		th125_bullets_advance(t);
	th125_player_advance(t);
	th125_lasers_advance(t);
	InterpolationDiag::Report(
		Config::InterpolatePlayerBody && th125_player_points_projected != 0 ? 1u : 0u,
		0u,
		0u,
		Config::InterpolateBulletsAndLasers ? th125_bullets_projected : 0u,
		Config::InterpolateBulletsAndLasers
			? th125_lasers_line_projected + th125_lasers_infinite_projected
			: 0u);
}

void th125_restore_positions() {
	th125_bullets_undo();
	th125_player_undo();
	th125_lasers_undo();
}

static HRESULT th125_present_hook() {
	IDirect3DDevice9* device = th125_device();
	if (device == nullptr)
		return E_FAIL;

	if (th125_perf_freq.QuadPart == 0)
		QueryPerformanceFrequency(&th125_perf_freq);

	LARGE_INTEGER base;
	QueryPerformanceCounter(&base);

	th125_capture_live_frame();

	++th125_present_calls;

	HRESULT result = d3d9_present_frame(device);
	overlay_mark_presentation();
	Limiter::MarkFrameWorkEnd();

	using FrameInterpolation::Result;
	FrameInterpolation::Run(SUCCEEDED(result) && th125_frame_ready, base, Limiter::FrameWork().QuadPart, [&](float t) {
		return FullRedraw::Present9(t, device) ? Result::Presented : Result::Stop;
	});
	th125_release_background_surface();

	th125_frame_ready = false;

	return result;
}

static void th125_skip_present_setup(DWORD address, size_t size) {
	BYTE patch[32];
	patch[0] = 0xE9;
	*(DWORD*)(patch + 1) = (address + size) - (address + 5);
	for (size_t i = 5; i < size; ++i)
		patch[i] = 0x90;
	patch_bytes(address, patch, size);
}

int __stdcall th125_window_update_hook(void* self) {
	Limiter::Tick();
	return CWindowManager__UpdateFast(self);
}

// ---------------------------------------------------------------------------
// Bullet pixel snapping
// ---------------------------------------------------------------------------
//
// The same two layers as th11 and th12. sub_459080 builds the four vertices and calls the CRT's
// floor (0x48CEC0) twice - 0x4591D1 for the left edge, 0x4592D5 for the top edge, both preceded by
// fstp qword [esp] (DD 1C 24) - and sub_458850 then rounds what came out, with the four frndint at
// 0x4588FA, 0x458908, 0x458916 and 0x458924, each followed by an fsub 0.5 and gated on test bl, 1.
// Every draw function reaches them the way th11's and th12's do: compute the vertices with
// sub_459080, then push 1 and commit with sub_458850.
//
// The draw function's flag is cleared only for bullet VMs, so its original four frndint still
// round every other sprite. The two calls to the CRT's floor in sub_459080 are also conditional:
// a bullet keeps the fractional edge, while every other sprite reaches the original floor.
//
// No copy of the sprite: bullet.anm's main atlas is A8R8G8B8 at 256x256, the same measurement th10
// through th12 give, so a sample crossing the sprite rectangle mixes into the 8-bit antialiased edge
// rather than into its neighbour.
static bool th125_vm_is_bullet(void* vm) {
	unsigned char* manager = (unsigned char*)*th125_bullet_manager;
	return pixel_snapping_vm_in_pool(vm, manager, 0x64, 0xA34, 2001);
}

static __declspec(naked) void th125_floor_hook() {
	__asm {
		push eax
		push ecx
		push edx
		mov eax, esi
		push eax
		call th125_vm_is_bullet
		add esp, 4
		test al, al
		pop edx
		pop ecx
		pop eax
		jne bullet
		push 0048CEC0h
		ret
	bullet:
		fld qword ptr [esp + 4]
		ret
	}
}

static __declspec(naked) void th125_draw_hook() {
	__asm {
		push eax
		push ecx
		push edx
		push eax
		call th125_vm_is_bullet
		add esp, 4
		test al, al
		pop edx
		pop ecx
		pop eax
		je original
		and byte ptr [esp + 4], 0FEh
	original:
		fld dword ptr ds:[004D8CD0h]
		push 00458856h
		ret
	}
}

static void th125_install_bullet_pixel_snapping() {
	static const unsigned int floor_sites[] = { 0x004591D1, 0x004592D5 };
	static const unsigned int draw = 0x00458850;
	static const BYTE draw_expected[] = { 0xD9, 0x05, 0xD0, 0x8C, 0x4D, 0x00 };
	th125_pixel_snapping_patched = -1;
	for (unsigned int i = 0; i < 2; i++) {
		const BYTE* site = (const BYTE*)floor_sites[i];
		if (site[0] != 0xE8 || *(const DWORD*)(site + 1) != 0x0048CEC0 - floor_sites[i] - 5) {
			printf("th125 floor call at 0x%08X doesn't look like a known one, skipping!\n", floor_sites[i]);
			return;
		}
	}
	if (memcmp((const void*)draw, draw_expected, sizeof(draw_expected)) != 0) {
		printf("th125 sprite draw entry at 0x%08X doesn't look like the known one, skipping!\n", draw);
		return;
	}
	for (unsigned int i = 0; i < 2; i++) {
		patch_call(floor_sites[i], th125_floor_hook);
	}
	patch_jmp(draw, th125_draw_hook);
	BYTE nop = 0x90;
	patch_bytes(draw + 5, &nop, 1);
	th125_pixel_snapping_patched = 1;
	printf("th125 bullets keep their fractional position; other sprites keep the game's rounding\n");
}

void th125_install_patches() {
	{
		// Skip the original frame limiter
		BYTE patch[] = { 0xEB, 0x5B };
		patch_bytes(0x0044F113, patch, sizeof(patch));
	}
	{
		// Force fast input latency mode
		BYTE patch[] = { 0xEB };
		patch_bytes(0x0044E2F7, patch, sizeof(patch)); // Skip over automatic
		patch_bytes(0x0044E30B, patch, sizeof(patch)); // Skip over normal
	}
	{
		// Hook window update
		patch_call(0x0044E327, th125_window_update_hook);
	}
	if (Config::D3D9Ex) {
		// Redirect Direct3DCreate9 call
		// IAT is being hooked, but thcrap also hooks Direct3DCreate9 in the same place
		// This should force our Direct3DCreate9 hook to be loaded no matter what
		patch_call(0x0044E179, Direct3DCreate9_hook);
	}
	if (Config::ReplaySpeedControl) {
		// Skip the original replay speed control stuff
		BYTE patch[] = { 0xEB };
		patch_bytes(0x0043C86C, patch, sizeof(patch));
	}
	// The hooks stay installed with interpolation off, so the in-game switch can enable it without
	// a restart. The present hook checks Limiter::PresentRate() before adding extra presentations.
	{
		BYTE* remove_call = (BYTE*)0x00461A7C;
		if (remove_call[0] == 0xE8 &&
			(DWORD)0x00461A7C + 5 + *(DWORD*)(remove_call + 1) == 0x00461C40) {
			patch_call(0x00461A7C, (void*)th125_remove_draw_task_extra_guard);
		} else {
			printf("th125 draw-task removal call doesn't look like the known one, skipping!\n");
		}

		BYTE* fade_call = (BYTE*)0x0040439B;
		if (fade_call[0] == 0xE8 &&
			(DWORD)0x0040439B + 5 + *(DWORD*)(fade_call + 1) == 0x00451720) {
			patch_call(0x0040439B, (void*)th125_fade_create_extra_guard);
		} else {
			printf("th125 stage fade call at 0x40439b doesn't look like the known one, skipping!\n");
		}

		static const DWORD render_calls[] = { 0x0044EE1E, 0x0044F231, 0x0044F3D9 };
		unsigned int render_patched = 0;
		for (DWORD address : render_calls) {
			BYTE* site = (BYTE*)address;
			if (site[0] == 0xE8 &&
				(DWORD)address + 5 + *(DWORD*)(site + 1) == 0x004619D0) {
				patch_call(address, (void*)Th125FullRedraw::Render);
				++render_patched;
			} else {
				printf("th125 draw call at 0x%x doesn't look like the known one, skipping!\n",
					address);
			}
		}

		static const DWORD present_sites[] = { 0x0044F02A, 0x0044F296, 0x0044F4B7 };
		unsigned int present_patched = 0;
		for (DWORD address : present_sites) {
			BYTE* site = (BYTE*)address;
			if (site[0] == 0xA1 && *(DWORD*)(site + 1) == 0x004D0CD8) {
				patch_call(address, (void*)th125_present_hook);
				th125_skip_present_setup(address + 5, 16);
				++present_patched;
			} else {
				printf("th125 present call at 0x%x doesn't look like the known one, skipping!\n",
					address);
			}
		}

		printf("Frame interpolation: %u draw call(s) and %u present call(s) taken over (setting %d)\n",
			render_patched, present_patched,
			Config::InterpolationFPS ? (int)Config::InterpolationFPS : Config::Interpolation);
		overlay_set_present_rate_follow_text(true);
	}
	if (Config::FixBulletPixelSnapping)
		th125_install_bullet_pixel_snapping();
}

FPSTarget th125_replay_callback() {
	if (*CReplayManager::InstancePtr && (*CReplayManager::InstancePtr)->mode == 1) {
		if (th125_paused())
			return FPSTarget::Game;
		// TODO: Reverse engineer this struct instead of being lazy
		auto input = *(DWORD*)0x004D8DA0;
		if (input & InputState::Focus)
			return FPSTarget::ReplaySlow;
		else if (input & (InputState::Skip | InputState::Shoot))
			return FPSTarget::ReplaySkip;
	}
	return FPSTarget::Game;
}
