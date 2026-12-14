// Touhou 14.3: Impossible Spell Card v1.00a

#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <d3d9.h>
#include <TlHelp32.h>
#include "patch_util.h"
#include "limiter.h"
#include "frame_interpolation_method_A/extra_state.h"
#include "frame_interpolation/interpolation_manager.h"
#include "d3d9_hook.h"
#include "config.h"
#include "overlay.h"
#include "frame_interpolation/player_interpolation.h"
#include "frame_interpolation/projectile_motion.h"
#include "frame_interpolation/sprite_motion.h"
#include "pixel_snapping.h"
#include "touhou143.h"
#include "touhou143_render.h"

using namespace Touhou143;

CReplayManager** CReplayManager::InstancePtr = (CReplayManager**)0x004E6B98;

int __fastcall th143_window_update_hook(void* self) {
	Limiter::Tick();
	return CWindowManager__UpdateFast(self);
}

// ---------------------------------------------------------------------------
// Frame interpolation, stage 0: replay the scene render and present it again
// ---------------------------------------------------------------------------
//
// th143 has three frame functions:
//
//   0x46EC20, 0x46EFE0 and 0x46F210
//
// They share the same scene render block:
//
//   0x445190(&unk_4E4C58)       set the camera's view and projection
//   CALL [device+0xBC]          SetViewport(camera+0xE0)
//   CALL [device+0xA4]          BeginScene
//   0x47A870                   reset the sprite queue
//   [0x4E51D0] = 0xFF
//   0x444910(&dword_4E47D0)    prepare the render context
//   0x401670                   run the scene draw tasks
//   0x47A8C0([0x538DE8])       draw the queued sprites
//   CALL [device+0x104]         SetTexture(0, NULL)
//   CALL [device+0xA8]          EndScene
//
// The render task calls are at 0x46ED1D, 0x46F12D and 0x46F2CC. The scene functions
// return after EndScene, then their update helpers take the game's own Present:
//
//   0x46EF4A, 0x46F1A6 and 0x46F3BC
//
// Each Present site is a 5 byte load of the device followed by 14 bytes that pass four
// null arguments and call Present through the device vtable. The extra presentation
// repeats only the draw chain above and calls the unhooked Present, so no update task,
// input poll, timer, random number consumer, replay step or screenshot code runs.

int (*th143_render_objects)() = (int(*)())0x00401670;

void** const th143_sprite_manager = (void**)0x00538DE8;

unsigned int th143_thprac_redraws;
unsigned int th143_thprac_module_misses;
unsigned int th143_thprac_signature_misses;
unsigned int th143_thprac_draw_data_misses;

// ---------------------------------------------------------------------------
// Frame interpolation, stage 1: project the enemy bullets forward
// ---------------------------------------------------------------------------
//
// The current stage's bullet manager is at [0x4E6A08]. Its constructor (0x412880)
// allocates 0x9BF6D0 bytes, constructs 2001 bullets of 0x13F4 bytes at manager+0x8C,
// and 0x4125C0 resets the pool and rebuilds the free list.
//
// Bullets in play are linked through a node at bullet+0x10. The first node is at
// manager+0x80, the bullet pointer is node[0], and the next node is node+4. The update
// task's walk at 0x413550 follows exactly that chain before calling 0x412A70 on each
// bullet. The draw task at 0x413730 walks six sprite lists at manager+0x14 and copies
// the bullet's logical position into the two animation objects it carries, so moving
// the logical position before the render is enough.
//
// A bullet's position is +0xBC0 (three floats), velocity +0xBCC (three floats),
// state +0xC0E (16 bits), and state timer +0x13C4. The state switch at 0x412B56 moves
// state 1 by one step, states 2 and 3 by half a step, state 5 by half a step once its
// timer reaches 3, and state 4 not at all. [0x4E40B0] is the game's global slowdown
// scale. The frame functions use the byte at 0x4E49C4 as updates per render minus one.
//
// The update and draw tasks stop for the pause object at [0x4E6A5C], flags at +0x80:
// the update task for ((flags | flags >> 2) & 1) or flags & 0x400, and the draw task
// for flags & 4. A held picture must not be projected.
static void** const th143_bullet_manager = (void**)0x004E6A08;
static const size_t th143_bullet_list_head = 0x80;
static const size_t th143_bullet_list_next = 0x04;
static const size_t th143_bullet_position = 0xBC0;
static const size_t th143_bullet_velocity = 0xBCC;
static const size_t th143_bullet_state = 0xC0E;
static const size_t th143_bullet_timer = 0x13C4;
static const size_t th143_bullet_flags = 0x20;
static float* const th143_time_scale = (float*)0x004E40B0;
static unsigned char* const th143_frames_per_render = (unsigned char*)0x004E49C4;
static void** const th143_pause_object = (void**)0x004E6A5C;
static const size_t th143_pause_flags = 0x80;

static const size_t th143_bullets_saved_max = 2000;
struct Th143SavedBullet {
	void* bullet;
	float position[3];
};
static Th143SavedBullet th143_saved_bullets[th143_bullets_saved_max];
static size_t th143_saved_bullets_count;
static unsigned int th143_bullets_in_play;
static unsigned int th143_bullets_moved;

static bool th143_bullets_held() {
	void* pause = *th143_pause_object;
	if (pause == nullptr)
		return false;
	const unsigned int flags = *(unsigned int*)((char*)pause + th143_pause_flags);
	return ((flags | (flags >> 2)) & 1) != 0 || (flags & 4) != 0 || (flags & 0x400) != 0;
}

// The stage raises bit 4 while its pause menu is up.
static bool th143_paused() {
	void* stage = *th143_pause_object;
	return stage != nullptr &&
		(*(unsigned int*)((char*)stage + th143_pause_flags) & 0x10) != 0;
}

static float th143_bullet_step_factor(
	unsigned short state, unsigned int flags, int timer) {
	switch (state) {
	case 1:
		return (flags & 0x200) != 0 ? 0.0f : 1.0f;
	case 2:
	case 3:
		return 0.5f;
	case 5:
		return timer >= 3 ? 0.5f : 0.0f;
	default:
		return 0.0f;
	}
}

static void th143_bullets_advance(float t) {
	th143_saved_bullets_count = 0;
	th143_bullets_in_play = 0;
	th143_bullets_moved = 0;

	void* manager = *th143_bullet_manager;
	if (manager == nullptr || th143_bullets_held())
		return;

	const float step = FrameInterpolation::ProjectileStep(t, *th143_frames_per_render, *th143_time_scale);
	void* node = *(void**)((char*)manager + th143_bullet_list_head);
	for (size_t guard = 0; node != nullptr && guard < th143_bullets_saved_max * 4; ++guard) {
		void* bullet = *(void**)node;
		void* next = *(void**)((char*)node + th143_bullet_list_next);
		if (bullet == nullptr)
			break;

		++th143_bullets_in_play;
		const float factor = th143_bullet_step_factor(
			*(unsigned short*)((char*)bullet + th143_bullet_state),
			*(unsigned int*)((char*)bullet + th143_bullet_flags),
			*(int*)((char*)bullet + th143_bullet_timer));
		if (factor != 0.0f && th143_saved_bullets_count < th143_bullets_saved_max) {
			float* position = (float*)((char*)bullet + th143_bullet_position);
			const float* velocity = (const float*)((char*)bullet + th143_bullet_velocity);
			Th143SavedBullet& saved = th143_saved_bullets[th143_saved_bullets_count++];
			saved.bullet = bullet;

			const float bullet_step = step * factor;
			for (int axis = 0; axis < 3; ++axis) {
				saved.position[axis] = position[axis];
				position[axis] += velocity[axis] * bullet_step;
			}
			++th143_bullets_moved;
		}
		node = next;
	}
}

static void th143_bullets_undo() {
	for (size_t i = 0; i < th143_saved_bullets_count; ++i) {
		const Th143SavedBullet& saved = th143_saved_bullets[i];
		float* position = (float*)((char*)saved.bullet + th143_bullet_position);
		for (int axis = 0; axis < 3; ++axis)
			position[axis] = saved.position[axis];
	}
	th143_saved_bullets_count = 0;
}

// ---------------------------------------------------------------------------
// Frame interpolation, stage 2: the player, its options and its shots
// ---------------------------------------------------------------------------
//
// The current player is at [0x4E6B88]. Its draw task (0x44E3F0) copies the
// player's logical position at +0x5E0 into the embedded animation object before
// queueing it, so the logical position is the player's real draw source.
//
// The eight option slots start at player+0xD6EC and are 0xE4 bytes each. A live
// slot has two sprite object ids at +0xB0/+0xB4; 0x44CB40 converts their
// subpixel position at +0x5C/+0x60 and writes it into both sprite objects.
//
// The player's fire uses 256 registry slots of 0xA4 bytes at player+0xDE18.
// A live slot has bit 0 of +0x10 set, and +0x98 points back to the shot object
// that owns the visible sprite. That object keeps its sprite id at +0x14 and its
// logical position at +0x54. 0x450A70 copies the position into the sprite while
// creating or updating the shot.
//
// Sprite ids resolve through the manager at [0x538DE8], which is also the
// argument to the game's lookup at 0x484280. Its indexed objects start at +0xDC,
// are 0x5E4 bytes each, and keep the drawn position at +0x59C, the full id at
// +0x540, and the in-use byte at +0x5DC. The player's sprites use this array.
//
// The player moves by input rather than by a directly readable velocity, and
// options and shots have their own motion. Their actual draw positions are
// therefore measured once per game frame, next to the game's own Present, and
// each extra presentation applies that measured delta without running updates.
// If the controls changed since that frame, 0x44CB40's integer speed table is
// used to rebuild the body step; option sprites receive the same correction.
static void** const th143_player = (void**)0x004E6B88;
static const size_t th143_player_position = 0x5E0;
static const size_t th143_player_state = 0x684;
static const size_t th143_player_options = 0xD6EC;
static const size_t th143_player_option_count = 8;
static const size_t th143_player_option_size = 0xE4;
static const size_t th143_player_option_sprite = 0xB0;
static const size_t th143_player_shots = 0xDE18;
static const size_t th143_player_shot_count = 256;
static const size_t th143_player_shot_size = 0xA4;
static const size_t th143_player_shot_live = 0x10;
static const size_t th143_player_shot_owner = 0x98;
static const size_t th143_shot_sprite = 0x14;
static const size_t th143_sprite_objects = 0xDC;
static const size_t th143_sprite_size = 0x5E4;
static const size_t th143_sprite_position = 0x59C;
static const size_t th143_sprite_id = 0x540;
static const size_t th143_sprite_live = 0x5DC;
static const float th143_max_step = 48.0f;

static const size_t th143_tracked_max =
	1 + th143_player_option_count * 2 + th143_player_shot_count;

static FrameInterpolation::SpriteMotion th143_motions[th143_tracked_max];
static unsigned int th143_motion_frame = 1;
static float* th143_tracked[th143_tracked_max];
static unsigned int th143_tracked_kind[th143_tracked_max];
static size_t th143_tracked_count;
static float th143_tracked_saved[th143_tracked_max][3];

static const unsigned int th143_kind_body = 0;
static const unsigned int th143_kind_shot = 1;

static unsigned int th143_body_tracked;
static unsigned int th143_options_tracked;
static unsigned int th143_options_live;
static unsigned int th143_shots_in_play;
static unsigned int th143_shot_sprites_tracked;
static unsigned int th143_sprites_untracked;
static float th143_player_movement;

static void* th143_sprite_by_id(unsigned int id) {
	const unsigned int index = id & 0x1FFF;
	if (id == 0 || index == 0x1FFF)
		return nullptr;

	void* manager = *th143_sprite_manager;
	if (manager == nullptr)
		return nullptr;

	char* sprite = (char*)manager + th143_sprite_objects + (size_t)index * th143_sprite_size;
	if (*(unsigned char*)(sprite + th143_sprite_live) == 0)
		return nullptr;
	if (*(unsigned int*)(sprite + th143_sprite_id) != id)
		return nullptr;
	return sprite;
}

static FrameInterpolation::SpriteMotion* th143_sprite_motion(void* sprite) {
	return FrameInterpolation::FindMotion(th143_motions, sprite, th143_motion_frame);
}

static bool th143_track(float* position, unsigned int kind) {
	if (th143_tracked_count >= th143_tracked_max)
		return false;
	for (size_t i = 0; i < th143_tracked_count; ++i) {
		if (th143_tracked[i] == position)
			return false;
	}

	FrameInterpolation::SpriteMotion* motion = th143_sprite_motion(position);
	if (motion == nullptr) {
		++th143_sprites_untracked;
		return false;
	}

	const float x = position[0];
	const float y = position[1];
	motion->Measure(th143_motion_frame, x, y, th143_max_step);

	th143_tracked[th143_tracked_count] = position;
	th143_tracked_kind[th143_tracked_count++] = kind;
	return true;
}

static void th143_player_measure() {
	th143_body_tracked = 0;
	th143_options_tracked = 0;
	th143_options_live = 0;
	th143_shots_in_play = 0;
	th143_shot_sprites_tracked = 0;
	th143_sprites_untracked = 0;
	th143_tracked_count = 0;
	++th143_motion_frame;

	void* player = *th143_player;
	if (player == nullptr)
		return;

	if (*(unsigned int*)((char*)player + th143_player_state) != 2) {
		if (th143_track((float*)((char*)player + th143_player_position), th143_kind_body)) {
			++th143_body_tracked;
			const FrameInterpolation::SpriteMotion* motion =
				th143_sprite_motion((char*)player + th143_player_position);
			if (motion != nullptr) {
				const float dx = motion->delta_x < 0.0f ? -motion->delta_x : motion->delta_x;
				const float dy = motion->delta_y < 0.0f ? -motion->delta_y : motion->delta_y;
				const float magnitude = dx > dy ? dx : dy;
				if (magnitude > th143_player_movement)
					th143_player_movement = magnitude;
			}
		}
	}

	for (size_t i = 0; i < th143_player_option_count; ++i) {
		const char* slot =
			(const char*)player + th143_player_options + i * th143_player_option_size;
		if (*(const unsigned int*)slot == 0)
			continue;
		bool found = false;
		for (int sprite_index = 0; sprite_index < 2; ++sprite_index) {
			const unsigned int id = *(const unsigned int*)(
				slot + th143_player_option_sprite + sprite_index * sizeof(unsigned int));
			void* sprite = th143_sprite_by_id(id);
			if (sprite == nullptr)
				continue;
			if (th143_track((float*)((char*)sprite + th143_sprite_position), th143_kind_body)) {
				++th143_options_tracked;
				found = true;
			}
		}
		if (found)
			++th143_options_live;
	}

	for (size_t i = 0; i < th143_player_shot_count; ++i) {
		const char* slot =
			(const char*)player + th143_player_shots + i * th143_player_shot_size;
		if ((*(const unsigned int*)(slot + th143_player_shot_live) & 1) == 0)
			continue;
		++th143_shots_in_play;
		const void* owner = *(void* const*)(slot + th143_player_shot_owner);
		if (owner == nullptr)
			continue;
		const unsigned int id = *(const unsigned int*)((const char*)owner + th143_shot_sprite);
		void* sprite = th143_sprite_by_id(id);
		if (sprite == nullptr)
			continue;
		if (th143_track((float*)((char*)sprite + th143_sprite_position), th143_kind_shot))
			++th143_shot_sprites_tracked;
	}
}

static unsigned int th143_fresh_input() {
	using Poll = unsigned int(__cdecl*)();
	return PlayerInterpolation::PollWithoutState<0x2C0>(
		(Poll)0x00401FA0, (void*)0x004E19D0);
}

static const FrameInterpolation::SpriteMotion* th143_body_motion() {
	void* player = *th143_player;
	if (player == nullptr || !th143_body_tracked)
		return nullptr;
	return th143_sprite_motion((float*)((char*)player + th143_player_position));
}

static PlayerInterpolation::Step th143_player_predicted_step() {
	PlayerInterpolation::Step step = { 0.0f, 0.0f };
	void* player = *th143_player;
	if (player == nullptr || th143_bullets_held())
		return step;

	unsigned int fresh_input;
	if (*CReplayManager::InstancePtr != nullptr &&
		(*CReplayManager::InstancePtr)->mode == 1) {
		const unsigned char* manager = *(unsigned char* const*)0x004E6B98;
		const unsigned char* header =
			manager == nullptr ? nullptr : *(const unsigned char* const*)(manager + 0x4C);
		const unsigned short* next =
			manager == nullptr || header == nullptr ||
			*(const int*)(manager + 0x50) >= *(const int*)(header + 4)
				? nullptr
				: *(const unsigned short* const*)(manager + 0x40);
		if (next != nullptr) {
			fresh_input = *next;
		} else {
			fresh_input = *(const unsigned short*)0x004E19D0;
		}
	} else {
		fresh_input = th143_fresh_input();
	}
	const PlayerInterpolation::Controls after =
		PlayerInterpolation::StandardControls(fresh_input, InputState::Focus);

	step = PlayerInterpolation::FromSpeeds(after.direction, after.focus,
		*(const int*)((const char*)player + 0x5F4), *(const int*)((const char*)player + 0x5F8),
		*(const int*)((const char*)player + 0x5FC), *(const int*)((const char*)player + 0x600));
	const float scale = *(const float*)((const char*)player + 0xD6DC) *
		*(const float*)0x004E40B0 / 128.0f;
	step.x *= scale;
	step.y *= scale;
	const float* position = (const float*)((const char*)player + th143_player_position);
	PlayerInterpolation::ClampStep(position[0], position[1], -184.0f, 184.0f, 32.0f, 432.0f,
		&step);
	return step;
}

static void th143_player_advance(float t) {
	const PlayerInterpolation::Step predicted = th143_player_predicted_step();
	const FrameInterpolation::SpriteMotion* body = th143_body_motion();
	const float extra_x = predicted.x - (body == nullptr ? 0.0f : body->delta_x);
	const float extra_y = predicted.y - (body == nullptr ? 0.0f : body->delta_y);
	for (size_t i = 0; i < th143_tracked_count; ++i) {
		float* position = th143_tracked[i];
		for (int axis = 0; axis < 3; ++axis)
			th143_tracked_saved[i][axis] = position[axis];
		const FrameInterpolation::SpriteMotion* motion = th143_sprite_motion(position);
		const bool move = th143_tracked_kind[i] == th143_kind_shot
		                      ? Config::InterpolatePlayerShots
		                      : Config::InterpolatePlayerBody;
		if (move && motion != nullptr) {
			float delta_x = motion->delta_x;
			float delta_y = motion->delta_y;
			if (th143_tracked_kind[i] != th143_kind_shot) {
				if (i == 0) {
					delta_x = predicted.x;
					delta_y = predicted.y;
				} else {
					delta_x += extra_x;
					delta_y += extra_y;
				}
			}
			position[0] += delta_x * t;
			position[1] += delta_y * t;
		}
	}
}

static void th143_player_undo() {
	for (size_t i = 0; i < th143_tracked_count; ++i) {
		float* position = th143_tracked[i];
		for (int axis = 0; axis < 3; ++axis)
			position[axis] = th143_tracked_saved[i][axis];
	}
}

// ---------------------------------------------------------------------------
// Frame interpolation, stage 3: the straight lasers
// ---------------------------------------------------------------------------
//
// The laser manager is at [0x4E6B6C]. Its list starts at manager+0x18, an
// object's next pointer is +0x08, and +0x10 == 1 means it has finished and is
// not drawn. Lasers queue sprite objects from their logical geometry.
//
// LaserLineInf and LaserInfiniteInf share the drawing fields the game uses:
// position +0x54 (three floats), angle +0x6C, and length/radius +0x70.
// Their vtables in this th143 executable are 0x4C5ED8 and 0x4C5E70.
// LaserBeamInf (0x4C5E08) has a stub draw and never reaches those fields.
// LaserCurveInf (0x4C5DA0) is deliberately excluded by the stage requirements.
//
// The line and infinite classes update position, angle and length in different
// places, so their actual drawing fields are measured once per game frame.
// Angle differences are normalized across the +-pi boundary. Extra
// presentations apply the measured deltas and restore all three fields.
static void** const th143_laser_manager = (void**)0x004E6B6C;
static const size_t th143_laser_list = 0x18;
static const size_t th143_laser_next = 0x08;
static const size_t th143_laser_state = 0x10;
static const size_t th143_laser_position = 0x54;
static const size_t th143_laser_angle = 0x6C;
static const size_t th143_laser_length = 0x70;
static const void* const th143_laser_line_vtable = (const void*)0x004C5ED8;
static const void* const th143_laser_infinite_vtable = (const void*)0x004C5E70;
static const size_t th143_lasers_max = 0x200 + 1;

struct Th143LaserMotion {
	void* laser;
	unsigned int frame;
	float last_position[3];
	float last_angle, last_length;
	float delta_position[3];
	float delta_angle, delta_length;
};

struct Th143MovedLaser {
	void* laser;
	float position[3];
	float angle, length;
};

static Th143LaserMotion th143_laser_motions[th143_lasers_max];
static unsigned int th143_laser_motion_frame = 1;
static Th143MovedLaser th143_moved_lasers[th143_lasers_max];
static size_t th143_moved_lasers_count;
static unsigned int th143_lasers_seen;
static unsigned int th143_lasers_projected;

static bool th143_straight_laser(const void* laser) {
	const void* vtable = *(const void* const*)laser;
	return vtable == th143_laser_line_vtable || vtable == th143_laser_infinite_vtable;
}

static bool th143_lasers_held() {
	void* pause = *th143_pause_object;
	if (pause == nullptr)
		return false;
	const unsigned int flags = *(unsigned int*)((char*)pause + th143_pause_flags);
	return (flags & (1 | 2 | 4 | 0x400)) != 0;
}

static float th143_angle_delta(float to, float from) {
	float delta = to - from;
	while (delta > 3.1415927f)
		delta -= 6.2831855f;
	while (delta < -3.1415927f)
		delta += 6.2831855f;
	return delta;
}

static Th143LaserMotion* th143_laser_motion(void* laser) {
	Th143LaserMotion* empty = nullptr;
	Th143LaserMotion* oldest = nullptr;
	for (size_t i = 0; i < th143_lasers_max; ++i) {
		Th143LaserMotion& motion = th143_laser_motions[i];
		if (motion.laser == laser)
			return &motion;
		if (motion.laser == nullptr) {
			if (empty == nullptr)
				empty = &motion;
			continue;
		}
		if (motion.frame == th143_laser_motion_frame)
			continue;
		if (oldest == nullptr || motion.frame < oldest->frame)
			oldest = &motion;
	}

	Th143LaserMotion* motion = empty != nullptr ? empty : oldest;
	if (motion == nullptr)
		return nullptr;
	memset(motion, 0, sizeof(*motion));
	motion->laser = laser;
	return motion;
}

static void th143_lasers_measure() {
	++th143_laser_motion_frame;
	th143_lasers_seen = 0;

	void* manager = *th143_laser_manager;
	if (manager == nullptr)
		return;

	void* laser = *(void**)((char*)manager + th143_laser_list);
	for (size_t guard = 0; laser != nullptr && guard < th143_lasers_max * 4; ++guard) {
		void* next = *(void**)((char*)laser + th143_laser_next);
		if (th143_straight_laser(laser) &&
			*(const int*)((char*)laser + th143_laser_state) != 1) {
			++th143_lasers_seen;
			const float* position = (const float*)((char*)laser + th143_laser_position);
			const float angle = *(const float*)((char*)laser + th143_laser_angle);
			const float length = *(const float*)((char*)laser + th143_laser_length);
			Th143LaserMotion* motion = th143_laser_motion(laser);
			if (motion != nullptr) {
				bool sane = motion->frame + 1 == th143_laser_motion_frame;
				for (int axis = 0; axis < 3 && sane; ++axis) {
					const float delta = position[axis] - motion->last_position[axis];
					sane = delta > -64.0f && delta < 64.0f;
				}
				if (sane) {
					for (int axis = 0; axis < 3; ++axis)
						motion->delta_position[axis] = position[axis] - motion->last_position[axis];
					motion->delta_angle = th143_angle_delta(angle, motion->last_angle);
					const float length_delta = length - motion->last_length;
					motion->delta_length =
						length_delta > -64.0f && length_delta < 64.0f ? length_delta : 0.0f;
				} else {
					memset(motion->delta_position, 0, sizeof(motion->delta_position));
					motion->delta_angle = 0.0f;
					motion->delta_length = 0.0f;
				}
				motion->frame = th143_laser_motion_frame;
				for (int axis = 0; axis < 3; ++axis)
					motion->last_position[axis] = position[axis];
				motion->last_angle = angle;
				motion->last_length = length;
			}
		}
		laser = next;
	}
}

static void th143_lasers_advance(float t) {
	th143_moved_lasers_count = 0;
	th143_lasers_projected = 0;
	void* manager = *th143_laser_manager;
	if (manager == nullptr || th143_lasers_held())
		return;

	void* laser = *(void**)((char*)manager + th143_laser_list);
	for (size_t guard = 0; laser != nullptr && guard < th143_lasers_max * 4; ++guard) {
		void* next = *(void**)((char*)laser + th143_laser_next);
		if (th143_straight_laser(laser) &&
			*(const int*)((char*)laser + th143_laser_state) != 1 &&
			th143_moved_lasers_count < th143_lasers_max) {
			Th143LaserMotion* motion = th143_laser_motion(laser);
			if (motion != nullptr && motion->frame == th143_laser_motion_frame) {
				Th143MovedLaser& moved = th143_moved_lasers[th143_moved_lasers_count++];
				moved.laser = laser;
				float* position = (float*)((char*)laser + th143_laser_position);
				float* angle = (float*)((char*)laser + th143_laser_angle);
				float* length = (float*)((char*)laser + th143_laser_length);
				for (int axis = 0; axis < 3; ++axis) {
					moved.position[axis] = position[axis];
					position[axis] += motion->delta_position[axis] * t;
				}
				moved.angle = *angle;
				moved.length = *length;
				*angle += motion->delta_angle * t;
				*length += motion->delta_length * t;
				if (*length < 0.0f)
					*length = 0.0f;
				++th143_lasers_projected;
			}
		}
		laser = next;
	}
}

static void th143_lasers_undo() {
	for (size_t i = 0; i < th143_moved_lasers_count; ++i) {
		const Th143MovedLaser& moved = th143_moved_lasers[i];
		float* position = (float*)((char*)moved.laser + th143_laser_position);
		for (int axis = 0; axis < 3; ++axis)
			position[axis] = moved.position[axis];
		*(float*)((char*)moved.laser + th143_laser_angle) = moved.angle;
		*(float*)((char*)moved.laser + th143_laser_length) = moved.length;
	}
	th143_moved_lasers_count = 0;
}

// The ASCII manager appends menu text records while drawing. Its update task resets the
// record count once per game frame, so replaying only the draw task would append on top
// of the game's records. Restore the count saved before the game's own draw for each
// extra pass; the extra pass then writes the same records from the same starting count.
void** const th143_text_object = (void**)0x004E69F8;
const size_t th143_text_record_count = 0x191AC;
const size_t th143_text_record_array = 0xBAC;

ExtraTextState th143_text = { th143_text_object, th143_text_record_count };

static LARGE_INTEGER th143_perf_freq;

// Set by th143_install_bullet_pixel_snapping (defined further down): 4 when the four frndint were
// replaced, -1 when a site did not match. Only the dump reads it.
static int th143_pixel_snapping_patched;

void th143_diag_dump() {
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
	fprintf(file, "th143 interpolation build: stage3-lasers-v1\n");
	fprintf(file, "logic frame rate: %.2f, configured presentation rate: %.2f\n",
		Limiter::game_fps, Limiter::PresentRate());
	fprintf(file, "frames recorded: %u\n", count);
	fprintf(file, "text records saved before scene draw: %u\n", th143_text.saved);
	fprintf(file, "bullets: %u in play, %u projected forward (last game frame)\n",
		th143_bullets_in_play, th143_bullets_moved);
	fprintf(file, "player: body=%u, option sprites=%u moved, %u sprite(s) untracked\n",
		th143_body_tracked, th143_options_tracked, th143_sprites_untracked);
	fprintf(file, "player shots: %u registry slot(s), %u sprite(s) moved\n",
		th143_shots_in_play, th143_shot_sprites_tracked);
	fprintf(file, "player movement: up to %.2f px per frame since the last dump\n",
		th143_player_movement);
	th143_player_movement = 0.0f;
	fprintf(file, "pixel snapping: conditional bullet path %d, draw at 0x47A0B0 holds %02X\n",
		th143_pixel_snapping_patched, *(unsigned char*)0x0047A0B0);
	fprintf(file, "lasers: %u Line/Infinite in play, %u projected forward "
		"(Curve and Beam are left alone)\n",
		th143_lasers_seen, th143_lasers_projected);
	fprintf(file, "thprac_C9 draw-only: %u redraw(s), module-misses=%u, "
		"signature-misses=%u, draw-data-misses=%u\n",
		th143_thprac_redraws, th143_thprac_module_misses,
		th143_thprac_signature_misses, th143_thprac_draw_data_misses);

	double presents = 0.0;
	double first = 0.0;
	double last = 0.0;
	for (unsigned int i = 0; i < count; ++i) {
		const auto& frame = InterpolationDiag::HistoryFrame(i);
		fprintf(file, "frame %4u: %u present(s)", i, frame.presents);
		for (unsigned int p = 0; p < frame.presents && p < InterpolationDiag::MaxTimes; ++p)
			fprintf(file, " [%u] %.2fms", p,
				(double)(frame.present_time[p].QuadPart - frame.base.QuadPart) * 1000.0 /
				(double)th143_perf_freq.QuadPart);
		fprintf(file, "\n");
		presents += frame.presents;
		if (i == 0)
			first = (double)frame.base.QuadPart;
		last = (double)frame.base.QuadPart;
	}
	if (last > first)
		fprintf(file, "average: %.3f presents per frame, %.1f presentations per second\n",
			presents / (double)count,
			presents * (double)th143_perf_freq.QuadPart / (last - first));

	fclose(file);
	printf("Wrote oilp_diag.txt\n");
}

void th143_project(float t) {
	if (Config::InterpolateBulletsAndLasers)
		th143_bullets_advance(t);
	th143_player_advance(t);
	if (Config::InterpolateBulletsAndLasers)
		th143_lasers_advance(t);
	InterpolationDiag::Report(
		Config::InterpolatePlayerBody ? th143_body_tracked : 0u,
		Config::InterpolatePlayerBody ? th143_options_live : 0u,
		Config::InterpolatePlayerShots ? th143_shot_sprites_tracked : 0u,
		Config::InterpolateBulletsAndLasers ? th143_bullets_moved : 0u,
		Config::InterpolateBulletsAndLasers ? th143_lasers_projected : 0u);
}

void th143_restore_positions() {
	th143_lasers_undo();
	th143_player_undo();
	th143_bullets_undo();
}

static HRESULT th143_present_hook() {
	IDirect3DDevice9* device = d3d9_hooked_device();
	if (device == nullptr)
		return E_FAIL;

	static bool freq_queried = false;
	if (!freq_queried) {
		freq_queried = true;
		QueryPerformanceFrequency(&th143_perf_freq);
	}

	LARGE_INTEGER base;
	QueryPerformanceCounter(&base);

	th143_player_measure();
	th143_lasers_measure();
	HRESULT result = d3d9_present_frame(device);
	overlay_mark_presentation();
	Limiter::MarkFrameWorkEnd();

	using FrameInterpolation::Result;
	FrameInterpolation::Run(SUCCEEDED(result), base, Limiter::FrameWork().QuadPart, [&](float t) {
		return FullRedraw::Present9(t) ? Result::Presented : Result::Skip;
	});

	return result;
}

static void th143_skip_present_setup(DWORD address) {
	const size_t size = 14;
	BYTE patch[size];
	patch[0] = 0xE9;
	*(DWORD*)(patch + 1) = (address + size) - (address + 5);
	for (size_t i = 5; i < size; ++i)
		patch[i] = 0x90;
	patch_bytes(address, patch, sizeof(patch));
}

// ---------------------------------------------------------------------------
// Bullet pixel snapping
//
// th143 rounds a sprite's four quad vertices to whole pixels when bit 0 of its flags
// argument is set, which is where a bullet's position stops being fractional. The four
// The draw function's flag is cleared only for bullet VMs, so its original four frndint
// still round every other sprite.
//
// This game has no second layer: the submit function builds the vertices itself from the
// sprite's own float position and nothing on that path calls the CRT's floor, unlike th10
// through th125 where a separate vertex function floored the edges first.
//
// No copy of the sprite: bullet.anm's main atlas is A8R8G8B8 with an 8-bit antialiased
// edge, so a sample crossing the sprite rectangle mixes into that gradient.
static bool th143_vm_is_bullet(void* vm) {
	unsigned char* manager = (unsigned char*)*th143_bullet_manager;
	return pixel_snapping_vm_in_pool(vm, manager, 0x8C, 0x13F4, 2001);
}

static __declspec(naked) void th143_draw_hook() {
	__asm {
		push eax
		push ecx
		push edx
		mov eax, dword ptr [esp + 16]
		push eax
		call th143_vm_is_bullet
		add esp, 4
		test al, al
		pop edx
		pop ecx
		pop eax
		je original
		and byte ptr [esp + 8], 0FEh
	original:
		push ebp
		mov ebp, esp
		sub esp, 14h
		push 0047A0B6h
		ret
	}
}

static void th143_install_bullet_pixel_snapping() {
	static const unsigned int draw = 0x0047A0B0;
	static const BYTE draw_expected[] = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x14 };
	th143_pixel_snapping_patched = -1;
	if (memcmp((const void*)draw, draw_expected, sizeof(draw_expected)) != 0) {
		printf("th143 sprite draw entry at 0x%08X doesn't look like the known one, skipping!\n", draw);
		return;
	}
	patch_jmp(draw, th143_draw_hook);
	BYTE nop = 0x90;
	patch_bytes(draw + 5, &nop, 1);
	th143_pixel_snapping_patched = 1;
	printf("th143 bullets keep their fractional position; other sprites keep the game's rounding\n");
}

void th143_install_patches() {
	{
		// Skip the original frame limiter
		BYTE patch[] = { 0xEB, 0x4A };
		patch_bytes(0x0046F02E, patch, sizeof(patch));
	}
	{
		// Force fast input latency mode
		BYTE patch[] = { 0xEB };
		patch_bytes(0x0046E2E6, patch, sizeof(patch)); // Skip over automatic
		patch_bytes(0x0046E304, patch, sizeof(patch)); // Skip over normal
	}
	{
		// Hook window update
		patch_call(0x0046E317, th143_window_update_hook);
	}
	if (Config::D3D9Ex) {
		// Redirect Direct3DCreate9 call
		// IAT is being hooked, but thcrap also hooks Direct3DCreate9 in the same place
		// This should force our Direct3DCreate9 hook to be loaded no matter what
		patch_call(0x0046DDEC, Direct3DCreate9_hook);

		// Extra NOP is needed because we're replacing a FF 15 call, which is 6 bytes long
		BYTE patch[] = { 0x90 };
		patch_bytes(0x0046DDF1, patch, sizeof(patch));
	}
	if (Config::ReplaySpeedControl) {
		// Skip the original replay speed control stuff
		BYTE patch[] = { 0xEB, 0x1A };
		patch_bytes(0x00455462, patch, sizeof(patch));
	}
	// The hooks stay installed with interpolation off, so the in-game switch can enable it without
	// a restart. The present hook checks Limiter::PresentRate() before adding extra presentations.
	{
		static const DWORD render_calls[] = {
			0x0046ED1D, 0x0046F12D, 0x0046F2CC
		};
		unsigned int render_patched = 0;
		for (DWORD address : render_calls) {
			BYTE* call = (BYTE*)address;
			if (call[0] == 0xE8 &&
				address + 5 + *(DWORD*)(call + 1) == (DWORD)th143_render_objects) {
				patch_call(address, (void*)Th143FullRedraw::Render);
				++render_patched;
			} else {
				printf("th143 render call at 0x%x doesn't look like the known one, skipping!\n",
					address);
			}
		}

		static const DWORD present_sites[] = {
			0x0046EF3A, 0x0046F196, 0x0046F3AC
		};
		unsigned int present_patched = 0;
		for (DWORD address : present_sites) {
			BYTE* site = (BYTE*)address;
			if (site[0] == 0xA1 && *(DWORD*)(site + 1) == 0x004E47D8) {
				patch_call(address, (void*)th143_present_hook);
				th143_skip_present_setup(address + 5);
				++present_patched;
			} else {
				printf("th143 present site at 0x%x doesn't look like the known one, skipping!\n",
					address);
			}
		}
		printf("Frame interpolation: %u render call(s) and %u present call(s) taken over (setting %d)\n",
			render_patched, present_patched,
			Config::InterpolationFPS ? (int)Config::InterpolationFPS : Config::Interpolation);
		overlay_set_present_rate_follow_text(true);
	}
	if (Config::FixBulletPixelSnapping)
		th143_install_bullet_pixel_snapping();
}

FPSTarget th143_replay_callback() {
	if (*CReplayManager::InstancePtr && (*CReplayManager::InstancePtr)->mode == 1) {
		if (th143_paused())
			return FPSTarget::Game;
		// TODO: Reverse engineer this struct instead of being lazy
		auto input = *(DWORD*)0x004E19D0;
		if (input & InputState::Focus)
			return FPSTarget::ReplaySlow;
		else if (input & (InputState::Skip | InputState::Shoot))
			return FPSTarget::ReplaySkip;
	}
	return FPSTarget::Game;
}
