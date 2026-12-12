// Touhou 15: Legacy of Lunatic Kingdom v1.00b

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <algorithm>
#include <vector>
#include "patch_util.h"
#include "limiter.h"
#include "d3d9_hook.h"
#include "config.h"
#include "overlay.h"
#include "tool_state.h"
#include "pixel_snapping.h"
#include "touhou15.h"
#include "player_interpolation.h"
#include "replay_practice_end.h"

using namespace Touhou15;

CReplayManager** CReplayManager::InstancePtr = (CReplayManager**)0x004E9BC4;

static const ReplayPracticeGuard th15_replay_practice_guard = {
	(const void* const*)0x004E9BC4,
	0x0C,
	(int*)0x004E73F0,
	0xC4,
	0x28,
	0x10,
	ReplayPracticeStageLayout::FixedHeaderTable,
};

int __fastcall th15_window_update_hook(void* self) {
	Limiter::Tick();
	replay_practice_tick();
	return CWindowManager__UpdateFast(self);
}

// ---------------------------------------------------------------------------
// Frame interpolation: cached extra presentations
// ---------------------------------------------------------------------------
//
// The default render runs once and records its ordered target, composition, static and dynamic
// operations. Extra presentations restore those targets and replay only the recorded operations.
//
// Original game scene, in execution order (addresses are call sites):
//   0x4724A6  BeginScene
//   0x4724B4  reset the sprite queue (0x47E3A0)
//   0x4724B9  prepare the render context (0x44D630, context 0x4E77D0)
//   0x4724CD  walk the render callbacks (0x401620)
//   0x4724D8  draw the queue (0x47E3F0, manager at [0x503C18])
//   0x4724E9  SetTexture(0, NULL)
//   0x4724F7  EndScene
//   0x4726EA  Present
// The two menu scenes have their own render/Present pairs at 0x4728DD/0x472946 and
// 0x472A7C/0x472B5C. Capture starts at the render call in each scene, before Present.
//
// Keep the full callback walk on the original pass. Drawing can change game state:
//   * Text appended by 0x40C410 survives until the next update. Repeating the walk can
//     darken menu text by drawing duplicates. [0x4E9A58] holds the text manager, with
//     0x138-byte records at +0xC20 and the count at +0x19220.
//   * Stage callback 0x40E800 can decrement the clear timer (+0x6760 at 0x40EF24)
//     and allocate a fade at 0x40EA1A. Replaying the cached result avoids advancing
//     the timer or registering a second fade. A full redraw fallback would need the
//     stage rollback and fade guard used by the original full redraw path.
//     The two stage slots [0x4E9A5C] and [0x4E9A60] point to 0x6788-byte objects.
//     The full redraw saved +0x339C (8 bytes), +0x02E8 (8) and +0x6750 (0x1C),
//     stopping before the timer's speed pointer at +0x676C. The allocation guard
//     used the game's failure path at 0x40EB02 to skip registering an extra fade.
//
// Frame interpolation, stage 1: project the bullets forward
// ---------------------------------------------------------------------------
//
// The bullets of a stage live in the bullet manager, which is created when a stage starts
// (0x418E00, which also loads bullet.anm for it) and released when it ends; 0x4E9A6C holds it and
// is zero while no stage is running.
//
// The manager owns a pool of 2000 bullets, allocated up front and threaded onto a free list, and a
// second list of the bullets that are in play. A bullet that is in play is entered into the second
// list with a node that is part of the bullet itself: the node holds the bullet followed by the
// next node, which is how the game's own update walks it (0x41A000).
//
// A bullet keeps three floats of position and three floats of velocity. The game moves the
// position by the velocity once per frame, scaled by the slowdown factor it applies to everything
// while the screen is full (0x419390, the update of one bullet). This is the movement that has to
// be reproduced for the extra presentations: they draw the state the game is in at the moment of
// the game's own present, so the state a fraction of a frame later is the same state with every
// bullet moved by velocity * that fraction. The game's own logic is never given the moved
// positions - they are put back right after the extra presentation's render.
//
// Two things about the game matter here and are reproduced:
//
//   - The game only renders every frames_per_render + 1 of its updates (the value at 0x4E79C4,
//     which its frame functions compare their counter against), so the step between two rendered
//     frames is that many of its update steps.
//   - While the pause screen holds the picture the bullets are neither updated nor drawn (the two
//     bullet tasks of the game at 0x41A5B0 and 0x41A5E0 test the pause object at 0x4E9A94 for
//     that), and a bullet that is waiting for a sub-pattern to start is moved by half a step.
//
// The drawn sprites follow the position on their own: the bullet draw pass copies the position into
// the two animation objects every bullet carries before handing them to the sprite queue.

// The bullet manager of the stage that is running (null while no stage is)
static void** const th15_bullet_manager = (void**)0x004E9A6C;
static const size_t th15_bullet_list_head = 0x6C; // in it: the first node of the bullets in play
static const size_t th15_bullet_list_next = 0x04; // in a node: the next node
static const size_t th15_bullet_position = 0xC38; // in a bullet: its position, 3 floats
static const size_t th15_bullet_velocity = 0xC44; // in a bullet: what it moves by, 3 floats
static const size_t th15_bullet_state = 0xC8A;    // in a bullet: what it's doing, 16 bits
static const size_t th15_bullet_flags = 0x20;     // in a bullet: 0x200 holds it (and hides it)
// The factor the game scales every movement with (1 unless the screen is full enough for it to
// slow down)
static float* const th15_time_scale = (float*)0x004E73E8;
// How many of the game's updates it runs per rendered frame, minus one
static unsigned char* const th15_frames_per_render = (unsigned char*)0x004E79C4;
// The object of the pause screen while it is up, and the flags of it the bullet tasks look at
static void** const th15_pause_object = (void**)0x004E9A94;
static const size_t th15_pause_flags = 0x90;

// The bullets that were moved for the presentation being drawn, and the positions they had. The
// pool holds 2000 of them, so the list of the ones in play can't be longer; only the bullets that
// were saved are moved, so a list that somehow grew past the array would only cost the projection
// of the bullets at its end.
static const size_t th15_bullets_saved_max = 2000;
struct Th15SavedBullet {
	void* bullet;
	float position[3];
};
static Th15SavedBullet th15_saved_bullets[th15_bullets_saved_max];
static size_t th15_saved_bullets_count;

// What the last presentation projected, for the diagnostics (see th15_diag_dump)
static unsigned int th15_bullets_in_play;
static unsigned int th15_bullets_moved;

// Whether the pause screen has the picture held. A picture the game isn't updating (or isn't
// drawing) must not be moved forward either.
static bool th15_bullets_held() {
	void* pause = *th15_pause_object;
	if (pause == nullptr)
		return false;
	const unsigned int flags = *(unsigned int*)((char*)pause + th15_pause_flags);
	// What the game's two bullet tasks stop for: the update task for the low bits, the draw task
	// for bit 2
	return ((flags | (flags >> 2)) & 1) != 0 || (flags & 4) != 0;
}

// The stage raises bit 4 while its pause menu is up.
static bool th15_paused() {
	void* stage = *th15_pause_object;
	return stage != nullptr &&
		(*(unsigned int*)((char*)stage + th15_pause_flags) & 0x10) != 0;
}

// How much of a frame's movement a bullet in this state gets. A bullet that is in play moves a
// whole step, one that is still waiting for its sub-pattern to start moves half of one (0x419390),
// and one that is in neither state doesn't move at all. 0x200 on a bullet holds it - the game
// neither moves nor draws such a bullet.
static float th15_bullet_step_factor(unsigned short state, unsigned int flags) {
	switch (state) {
	case 1:
		return (flags & 0x200) != 0 ? 0.0f : 1.0f;
	case 2:
	case 3:
	case 5:
		return 0.5f;
	default:
		return 0.0f;
	}
}

// Moves every bullet in play forward by t frames (t = 0 is the state the game is in) and remembers
// what it changed, so th15_bullets_undo can put it back.
static void th15_bullets_advance(float t) {
	th15_saved_bullets_count = 0;
	th15_bullets_in_play = 0;
	th15_bullets_moved = 0;

	void* manager = *th15_bullet_manager;
	if (manager == nullptr || th15_bullets_held())
		return;

	unsigned int frames_per_render = *th15_frames_per_render;
	if (frames_per_render > 2) // the game's own setting only goes to 2
		frames_per_render = 2;

	float scale = *th15_time_scale;
	if (!(scale > 0.0f) || scale > 2.0f)
		scale = 1.0f;

	const float step = t * (float)(frames_per_render + 1) * scale;

	void* node = *(void**)((char*)manager + th15_bullet_list_head);
	// The list is at most as long as the pool, and this runs with the game paused in its own frame
	// function, so it can't change under us; the bound is there to keep a list that got corrupted
	// some other way from running away with the frame.
	for (size_t guard = 0; node != nullptr && guard < th15_bullets_saved_max * 4; ++guard) {
		void* bullet = *(void**)node;
		void* next = *(void**)((char*)node + th15_bullet_list_next);
		if (bullet == nullptr)
			break;

		++th15_bullets_in_play;
		const float factor = th15_bullet_step_factor(
			*(unsigned short*)((char*)bullet + th15_bullet_state),
			*(unsigned int*)((char*)bullet + th15_bullet_flags));
		if (factor != 0.0f && th15_saved_bullets_count < th15_bullets_saved_max) {
			float* position = (float*)((char*)bullet + th15_bullet_position);
			const float* velocity = (const float*)((char*)bullet + th15_bullet_velocity);
			Th15SavedBullet& saved = th15_saved_bullets[th15_saved_bullets_count++];
			saved.bullet = bullet;

			const float bullet_step = step * factor;
			for (int axis = 0; axis < 3; ++axis) {
				saved.position[axis] = position[axis];
				position[axis] += velocity[axis] * bullet_step;
			}
			++th15_bullets_moved;
		}

		node = next;
	}
}

// Puts the positions of every bullet th15_bullets_advance moved back, so the game's own logic sees
// the state it left behind and not the projected one.
static void th15_bullets_undo() {
	for (size_t i = 0; i < th15_saved_bullets_count; ++i) {
		const Th15SavedBullet& saved = th15_saved_bullets[i];
		float* position = (float*)((char*)saved.bullet + th15_bullet_position);
		for (int axis = 0; axis < 3; ++axis)
			position[axis] = saved.position[axis];
	}
	th15_saved_bullets_count = 0;
}

// ---------------------------------------------------------------------------
// Frame interpolation, stage 1: the player, its options and its shots
// ---------------------------------------------------------------------------
//
// The player of the stage that is running is at 0x4E9BB8 (null in the menus and before a stage
// starts). Its own picture is the animation object at +0x10, and the render pass of the player
// copies its position (+0x618) into that object's position (0x4559D0), so moving the position
// moves the player's sprite the same way the bullets' position does.
//
// Everything else the player puts on screen is positioned by the update instead, so those sprites
// have to be moved themselves:
//
//   - the options (the sub-shots that sit beside the player) are 8 slots of 0xE4 bytes at +0x668.
//     A slot that is up keeps two sprite object ids at +0xB0/+0xB4 and a position in 1/128 pixel
//     units at +0x5C, which the update walks toward the player's position (0x4540E0).
//   - the player's shots (the bullets it fires) are 256 slots of 0xC0 bytes at +0xD88. A live slot
//     keeps its sprite object id at +0x08 and its position in pixels at +0x48, which the update
//     copies into the sprite and then moves (0x4591C0).
//
// The player moves by what the input says rather than by a velocity that could be read back, and
// the options and shots move by what comes out of that plus their own motion, so what each sprite
// moves by in a frame is measured instead of read: every game frame the positions are compared
// with the ones of the frame before, and the extra presentations move the sprites by that
// difference times the fraction of a frame they stand for. Something that didn't move - a held
// picture, a paused game - comes out as zero on its own.

static void** const th15_player = (void**)0x004E9BB8;
static const size_t th15_player_position = 0x618;      // the player's own position, 3 floats
static const size_t th15_player_options = 0x668;       // 8 slots of 0xE4 bytes
static const size_t th15_player_option_count = 8;
static const size_t th15_player_option_size = 0xE4;
static const size_t th15_player_option_position = 0x5C; // 2 ints, in 1/128 of a pixel
static const size_t th15_player_option_sprite = 0xB0;   // 2 object ids
static const size_t th15_player_shots = 0xD88;         // 256 slots of 0xC0 bytes
static const size_t th15_player_shot_count = 256;
static const size_t th15_player_shot_size = 0xC0;
static const size_t th15_player_shot_live = 0x8C;       // nonzero while the shot is in use
static const size_t th15_player_shot_sprite = 0x08;     // the sprite's object id
static const size_t th15_player_shot_position = 0x48;   // its position, 3 floats in pixels
static const size_t th15_object_position = 0x5EC;      // in an animation object
static const float th15_subpixel = 1.0f / 128.0f;
// Nothing on screen moves this far in one frame (the player's own speed is a few pixels), so a
// difference bigger than this is a slot that was handed to another object, not a movement
static const float th15_max_step = 48.0f;

// One thing to move for an extra presentation: the animation object whose position is shifted, and
// where the movement that drives it is measured (the object itself for the player, the slot of the
// option or shot for their sprites)
static const size_t th15_tracked_max = 1 + th15_player_option_count * 2 + th15_player_shot_count;

// What one sprite moved by. This has to outlive the frame it was measured in: what is on screen
// changes from frame to frame (shots come and go), so the list of the sprites to move is built
// again every frame, and the position of the frame before can't be kept in that list.
struct Th15SpriteMotion {
	void* sprite;         // the animation object it is about, null while the entry is free
	unsigned int frame;   // the frame it was last measured in
	float last_x, last_y;
	float delta_x, delta_y;
};

struct Th15Tracked {
	float* shift;             // the position that gets moved (3 floats)
	Th15SpriteMotion* motion; // what it moved by, from the frame before
	unsigned int kind;        // body (options included) or player shot
};

static const unsigned int th15_kind_body = 0;
static const unsigned int th15_kind_shot = 1;

static Th15SpriteMotion th15_motions[th15_tracked_max];
static unsigned int th15_motion_frame = 1;
static Th15Tracked th15_tracked[th15_tracked_max];
static size_t th15_tracked_count;
static float th15_tracked_saved[th15_tracked_max][3];

// Diagnostics: the largest movement the player's own position had since the last dump
static float th15_player_movement;
// Diagnostics: how many sprites this frame couldn't be given a movement record (see
// th15_sprite_motion - it should stay 0)
static unsigned int th15_sprites_untracked;
static unsigned int th15_options_live;
static unsigned int th15_shots_live;
static std::vector<void*> th15_dynamic_vms;

// The animation object a sprite id refers to: the same lookup the game does (0x488510), written
// out instead of called. Calling it would be the way to get this wrong - it takes its argument on
// the stack, and a call through a function pointer is not put together with that in mind, so the
// garbage it gets back hands back a pointer that is not an animation object at all. The manager
// at 0x503C18 keeps its objects in slots of 0x620 starting at +0xEC, each of them with the id it
// belongs to at +0x544 and an "in use" byte at +0x618, and ids whose low 13 bits are 0x1FFF are
// on one of the manager's two lists instead (the player's sprites never are).
static void* th15_object_by_id(unsigned int id) {
	const unsigned int index = id & 0x1FFF;
	if (id == 0 || index == 0x1FFF)
		return nullptr;

	void* manager = *(void**)0x00503C18;
	if (manager == nullptr)
		return nullptr;

	char* object = (char*)manager + 0xEC + (size_t)index * 0x620;
	if (*(unsigned char*)(object + 0x618) == 0)
		return nullptr;
	if (*(unsigned int*)(object + 0x544) != id)
		return nullptr;
	return object;
}

// The record of a sprite, made the first time it is seen (sprite is the position it is moved by).
//
// Nothing tells a sprite that is gone from a slot that is still up, so a record can't be dropped
// when its sprite stops being drawn - which means they have to be recycled instead. Without that,
// everything a stage ever puts on screen keeps a record of its own, the table fills up, and from
// then on every sprite that isn't in it already quietly stops being moved (the player itself is
// the first to suffer when a stage is started again, since it is built at another address then).
//
// The one that was measured longest ago is the one recycled: a record that wasn't measured in the
// frame right before this one has nothing to compare against anyway. A record that is in use this
// frame is never taken, so the sprite it belongs to keeps moving with the others.
static Th15SpriteMotion* th15_sprite_motion(void* sprite) {
	Th15SpriteMotion* empty = nullptr;
	Th15SpriteMotion* oldest = nullptr;
	for (size_t i = 0; i < th15_tracked_max; ++i) {
		Th15SpriteMotion& motion = th15_motions[i];
		if (motion.sprite == sprite)
			return &motion;
		if (motion.sprite == nullptr) {
			if (empty == nullptr)
				empty = &motion;
			continue;
		}
		if (motion.frame == th15_motion_frame)
			continue;
		if (oldest == nullptr || motion.frame < oldest->frame)
			oldest = &motion;
	}

	Th15SpriteMotion* motion = empty != nullptr ? empty : oldest;
	if (motion == nullptr)
		return nullptr;
	motion->sprite = sprite;
	motion->frame = 0;
	motion->last_x = 0.0f;
	motion->last_y = 0.0f;
	motion->delta_x = 0.0f;
	motion->delta_y = 0.0f;
	return motion;
}

// Adds a sprite to what this frame moves, and works out what it moved by since the frame before
// out of the position that the game's own update left in watch
static void th15_track(float* shift, const void* watch, bool watch_is_int, unsigned int kind) {
	if (th15_tracked_count >= th15_tracked_max)
		return;
	// Two ids can name the same sprite (the game doesn't mind), and moving one twice would put it
	// twice as far out and only be able to put back one of the two
	for (size_t i = 0; i < th15_tracked_count; ++i) {
		if (th15_tracked[i].shift == shift)
			return;
	}
	Th15SpriteMotion* motion = th15_sprite_motion(shift);
	if (motion == nullptr) {
		++th15_sprites_untracked;
		return;
	}

	float x, y;
	if (watch_is_int) {
		x = (float)*(const int*)watch * th15_subpixel;
		y = (float)*((const int*)watch + 1) * th15_subpixel;
	} else {
		x = *(const float*)watch;
		y = *((const float*)watch + 1);
	}

	// Only a sprite that was measured in the frame right before this one has something to compare
	// against (one that just appeared, or that came back after the game didn't draw for a while,
	// hasn't moved as far as this can tell)
	if (motion->frame + 1 == th15_motion_frame) {
		const float dx = x - motion->last_x;
		const float dy = y - motion->last_y;
		// The pools hand their slots out again, and the object that used to be there is somewhere
		// else entirely - that difference is not something to project
		if (dx > -th15_max_step && dx < th15_max_step && dy > -th15_max_step && dy < th15_max_step) {
			motion->delta_x = dx;
			motion->delta_y = dy;
		} else {
			motion->delta_x = 0.0f;
			motion->delta_y = 0.0f;
		}
	} else {
		motion->delta_x = 0.0f;
		motion->delta_y = 0.0f;
	}
	motion->frame = th15_motion_frame;
	motion->last_x = x;
	motion->last_y = y;

	Th15Tracked& tracked = th15_tracked[th15_tracked_count++];
	tracked.shift = shift;
	tracked.motion = motion;
	tracked.kind = kind;
}

// Collects what is on screen this frame and works out what it moved by since the frame before.
// This runs once per game frame, from the game's own present (see th15_present_hook).
static void th15_player_measure() {
	th15_tracked_count = 0;
	th15_sprites_untracked = 0;
	th15_options_live = 0;
	th15_shots_live = 0;
	th15_dynamic_vms.clear();
	++th15_motion_frame;

	void* player = *th15_player;
	if (player == nullptr)
		return;

	// The player itself: its own position is what the render pass reads
	th15_track((float*)((char*)player + th15_player_position),
		(const char*)player + th15_player_position, false, th15_kind_body);
	if (th15_tracked_count > 0) {
		const Th15SpriteMotion* motion = th15_tracked[0].motion;
		const float x = motion->delta_x < 0.0f ? -motion->delta_x : motion->delta_x;
		const float y = motion->delta_y < 0.0f ? -motion->delta_y : motion->delta_y;
		const float magnitude = x > y ? x : y;
		if (magnitude > th15_player_movement)
			th15_player_movement = magnitude;
	}

	// The options, and the shots, are only measured while they are up
	for (size_t i = 0; i < th15_player_option_count; ++i) {
		const char* slot = (const char*)player + th15_player_options + i * th15_player_option_size;
		if (*(const int*)slot == 0)
			continue;
		bool found = false;
		for (int sprite = 0; sprite < 2; ++sprite) {
			void* object = th15_object_by_id(*(const unsigned int*)(slot + th15_player_option_sprite + sprite * 4));
			if (object == nullptr)
				continue;
			if (Config::InterpolatePlayerBody)
				th15_dynamic_vms.push_back(object);
			th15_track((float*)((char*)object + th15_object_position),
				slot + th15_player_option_position, true, th15_kind_body);
			found = true;
		}
		if (found)
			++th15_options_live;
	}

	for (size_t i = 0; i < th15_player_shot_count; ++i) {
		const char* slot = (const char*)player + th15_player_shots + i * th15_player_shot_size;
		if (*(const int*)(slot + th15_player_shot_live) == 0)
			continue;
		void* object = th15_object_by_id(*(const unsigned int*)(slot + th15_player_shot_sprite));
		if (object == nullptr)
			continue;
		if (Config::InterpolatePlayerShots)
			th15_dynamic_vms.push_back(object);
		th15_track((float*)((char*)object + th15_object_position),
			slot + th15_player_shot_position, false, th15_kind_shot);
		++th15_shots_live;
	}

	std::sort(th15_dynamic_vms.begin(), th15_dynamic_vms.end());
	th15_dynamic_vms.erase(
		std::unique(th15_dynamic_vms.begin(), th15_dynamic_vms.end()),
		th15_dynamic_vms.end());
}

static unsigned int th15_fresh_input() {
	using Poll = unsigned short(__cdecl*)();
	return PlayerInterpolation::PollWithoutState<0x2C0>(
		(Poll)0x00401F50, (void*)0x004E6D10);
}

static PlayerInterpolation::Step th15_player_predicted_step() {
	PlayerInterpolation::Step step = { 0.0f, 0.0f };
	void* player = *th15_player;
	if (player == nullptr || th15_bullets_held())
		return step;

	unsigned int fresh_input;
	if (*CReplayManager::InstancePtr != nullptr &&
		(*CReplayManager::InstancePtr)->mode == 1) {
		const unsigned char* manager = *(unsigned char* const*)0x004E9BC4;
		if (!PlayerInterpolation::ReplayStageInput(
			manager, 0x0C, 0xC4, 0x28, *(const int*)0x004E73F0, &fresh_input)) {
			if (manager == nullptr)
				return step;
			fresh_input = *(const unsigned short*)0x004E6F28;
		}
	} else {
		fresh_input = th15_fresh_input();
	}
	const PlayerInterpolation::Controls after =
		PlayerInterpolation::StandardControls(fresh_input, InputState::Focus);

	step = PlayerInterpolation::FromSpeeds(after.direction, after.focus,
		*(const int*)((const char*)player + 0x16298), *(const int*)((const char*)player + 0x1629C),
		*(const int*)((const char*)player + 0x162A0), *(const int*)((const char*)player + 0x162A4));
	const float scale = *(const float*)((const char*)player + 0x162D0) *
		*(const float*)0x004E73E8 / 128.0f;
	step.x *= scale;
	step.y *= scale;
	const float* position = (const float*)((const char*)player + th15_player_position);
	PlayerInterpolation::ClampStep(position[0], position[1], -184.0f, 184.0f, 32.0f, 432.0f,
		&step);
	return step;
}

// Moves the player, its options and its shots t frames ahead of the state the game is in, and
// remembers what it changed
static void th15_player_advance(float t) {
	const PlayerInterpolation::Step predicted = th15_player_predicted_step();
	const float extra_x = predicted.x - (th15_tracked_count == 0 ? 0.0f : th15_tracked[0].motion->delta_x);
	const float extra_y = predicted.y - (th15_tracked_count == 0 ? 0.0f : th15_tracked[0].motion->delta_y);
	for (size_t i = 0; i < th15_tracked_count; ++i) {
		const Th15Tracked& tracked = th15_tracked[i];
		float* position = tracked.shift;
		for (int axis = 0; axis < 3; ++axis) {
			th15_tracked_saved[i][axis] = position[axis];
		}
		const bool move = tracked.kind == th15_kind_shot
		                      ? Config::InterpolatePlayerShots
		                      : Config::InterpolatePlayerBody;
		if (move) {
			float delta_x = tracked.motion->delta_x;
			float delta_y = tracked.motion->delta_y;
			if (tracked.kind != th15_kind_shot) {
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

static void th15_player_undo() {
	for (size_t i = 0; i < th15_tracked_count; ++i) {
		float* position = th15_tracked[i].shift;
		for (int axis = 0; axis < 3; ++axis)
			position[axis] = th15_tracked_saved[i][axis];
	}
}

// ---------------------------------------------------------------------------
// Frame interpolation, stage 1: the straight lasers
// ---------------------------------------------------------------------------
//
// The lasers of a stage live in a manager of their own (0x4E9BA0, 0x610 bytes). It is a task:
// its update (0x4417E0) and its draw (0x441990) both walk the same list, whose first laser is at
// manager+0x14 and whose links are the object's own +0x08 (next) and +0x04 (previous). Each walk
// calls the object's own virtual function for it - the update one at vtable+0x10, the draw one at
// vtable+0x14 - and the draw one is what matters here.
//
// The line laser's draw (0x443860) builds its picture out of three of its own fields: the
// position at +0x54, the angle at +0x6C and the length at +0x70. It copies the position into the
// sprites it draws and puts the far end of the beam at position + polar(angle, length), so moving
// those fields moves the laser, exactly like the player's position moves the player.
//
// The same measurement is used as for the player, for the same reason (a laser's own update is
// what moves it, and it grows and turns as it does), and the curve laser is left out on purpose:
// LaserCurveInf (vtable 0x4CC820) is the one the requirements say not to do. The others -
// LaserLineInf (0x4CC964), LaserInfiniteInf (0x4CC8F8) and LaserBeamInf (0x4CC88C) - are straight
// and are handled, and anything else that turns up in the list (the manager's own root entry, for
// one) is skipped by only ever looking at objects with one of those three vtables.

static void** const th15_laser_manager = (void**)0x004E9BA0;
static const size_t th15_laser_list = 0x14;      // the first laser of the list
static const size_t th15_laser_next = 0x08;      // in a laser: the next one
static const size_t th15_laser_position = 0x54;  // where it starts, 3 floats
static const size_t th15_laser_angle = 0x6C;     // the direction it points in, radians
static const size_t th15_laser_length = 0x70;    // how far it reaches

// One class of straight laser: where it keeps what it moves by, and what it grows towards. The beam
// class is deliberately not in here: its own update (vtable+0x10, 0x44B7D0) is a stub that just
// returns 0, so it never moves and there is nothing to project for it. The curve class is left out
// as the requirements ask.
//
// The two classes keep what they move by in different places, so it is picked by vtable along with
// which classes are straight at all (see touhou13.cpp for the same table there):
//
//   LaserLineInf      velocity 0x60/0x64/0x68, the length grows by the rate at 0x78 up to 0x5E4,
//                     and it does not turn on its own - its update (0x4430E0) never writes the
//                     angle.
//   LaserInfiniteInf  velocity 0x5E0/0x5E4/0x5E8, the angle turns by 0x5F0 and the length grows by
//                     the same 0x78 up to 0x5F4.
struct Th15LaserLayout {
	const void* vtable;
	size_t velocity;            // 3 floats
	size_t angle_speed;         // 0 for a class that doesn't turn
	size_t length_speed;
	size_t length_limit;
	size_t length_limit_subtract;
};

static const Th15LaserLayout th15_laser_layouts[] = {
	{ (const void*)0x004CC964, 0x60,  0,     0x78, 0x5E4, 0 },
	{ (const void*)0x004CC8F8, 0x5E0, 0x5F0, 0x78, 0x5F4, 0 },
};

static const size_t th15_lasers_max = 0x200 + 1; // the manager's own limit, plus its root entry

struct Th15LaserMoved {
	void* laser;
	float position[3];
	float angle, length;
};

static Th15LaserMoved th15_lasers_moved[th15_lasers_max];
static size_t th15_lasers_moved_count;
static unsigned int th15_lasers_seen;
static unsigned int th15_lasers_projected;

// The layout of the class this laser is, or null if it isn't one of the straight ones
static const Th15LaserLayout* th15_laser_layout(const void* laser) {
	const void* vtable = *(const void* const*)laser;
	for (size_t i = 0; i < sizeof(th15_laser_layouts) / sizeof(th15_laser_layouts[0]); ++i) {
		if (vtable == th15_laser_layouts[i].vtable)
			return &th15_laser_layouts[i];
	}
	return nullptr;
}

// Moves the straight lasers t frames ahead of the state the game is in, and remembers what it
// changed. Each laser is put where the velocity it carries right now would have it t frames from
// here: the game's own update adds velocity * the global scale to the position once per frame, and
// this is that same step for the fraction of a frame this presentation stands for.
static void th15_lasers_advance(float t) {
	th15_lasers_moved_count = 0;
	th15_lasers_seen = 0;
	th15_lasers_projected = 0;

	void* manager = *th15_laser_manager;
	if (manager == nullptr || th15_bullets_held())
		return;

	unsigned int frames_per_render = *th15_frames_per_render;
	if (frames_per_render > 2) // the game's own setting only goes to 2
		frames_per_render = 2;

	float scale = *th15_time_scale;
	if (!(scale > 0.0f) || scale > 2.0f)
		scale = 1.0f;

	const float step = t * (float)(frames_per_render + 1) * scale;

	void* laser = *(void**)((char*)manager + th15_laser_list);
	// The list is the game's own and this runs where nothing can change it; the bound is only so a
	// list that got broken some other way can't run away with the frame
	for (size_t guard = 0; laser != nullptr && guard < th15_lasers_max * 4; ++guard) {
		void* next = *(void**)((char*)laser + th15_laser_next);
		const Th15LaserLayout* layout = th15_laser_layout(laser);
		if (layout != nullptr && th15_lasers_moved_count < th15_lasers_max) {
			++th15_lasers_seen;
			Th15LaserMoved& moved = th15_lasers_moved[th15_lasers_moved_count++];
			moved.laser = laser;

			float* position = (float*)((char*)laser + th15_laser_position);
			float* angle = (float*)((char*)laser + th15_laser_angle);
			float* length = (float*)((char*)laser + th15_laser_length);
			for (int axis = 0; axis < 3; ++axis)
				moved.position[axis] = position[axis];
			moved.angle = *angle;
			moved.length = *length;

			const float* velocity = (const float*)((char*)laser + layout->velocity);
			for (int axis = 0; axis < 3; ++axis)
				position[axis] += velocity[axis] * step;

			if (layout->angle_speed != 0) {
				*angle += *(const float*)((char*)laser + layout->angle_speed) * step;
				// the game keeps the angle in [0, 2 pi) and hands it out from there
				while (*angle < 0.0f)
					*angle += 6.28318531f;
				while (*angle >= 6.28318531f)
					*angle -= 6.28318531f;
			}

			if (layout->length_speed != 0) {
				float limit = *(const float*)((char*)laser + layout->length_limit);
				if (layout->length_limit_subtract != 0)
					limit -= *(const float*)((char*)laser + layout->length_limit_subtract);
				*length += *(const float*)((char*)laser + layout->length_speed) * step;
				if (limit > 0.0f && *length > limit)
					*length = limit;
			}
			++th15_lasers_projected;
		}
		laser = next;
	}
}

static void th15_lasers_undo() {
	for (size_t i = 0; i < th15_lasers_moved_count; ++i) {
		const Th15LaserMoved& moved = th15_lasers_moved[i];
		float* position = (float*)((char*)moved.laser + th15_laser_position);
		for (int axis = 0; axis < 3; ++axis)
			position[axis] = moved.position[axis];
		*(float*)((char*)moved.laser + th15_laser_angle) = moved.angle;
		*(float*)((char*)moved.laser + th15_laser_length) = moved.length;
	}
	th15_lasers_moved_count = 0;
}

// The plain calls the render block makes into the game
static auto th15_reset_sprite_queue = (void(*)())0x0047E3A0;
static auto th15_prepare_render = (void(__fastcall*)(void*))0x0044D630; // ECX = the render context
static auto th15_render_objects = (void(*)())0x00401620;                // renders every object
static auto th15_draw_sprite_queue = (void(__fastcall*)(void*))0x0047E3F0; // ECX = the queue's owner

// thprac builds its UI on return from scene update (0x4015FA) and draws it on return
// from the object walk (0x40170A). Cache replay skips that walk. Reuse the UI frame
// observed by WatchFrameReady and invoke only its draw entry after composition.
static unsigned char* const th15_tool_frame_address = (unsigned char*)0x004015FA;
static unsigned char* const th15_tool_draw_address = (unsigned char*)0x0040170A;

// ---------------------------------------------------------------------------
// Frame interpolation: default-frame layer cache
// ---------------------------------------------------------------------------

static const size_t th15_sprite_manager = 0x00503C18;
static const size_t th15_anm_render_state = 0x187FBA0;
static const size_t th15_anm_render_state_size = 0x0E;
static const size_t th15_anm_queue_origin_x = 0xD0;
static const size_t th15_anm_queue_origin_y = 0xD4;
struct Th15RenderTexture {
	IDirect3DTexture9* texture;
	IDirect3DSurface9* surface;
	IDirect3DDevice9* device;
	UINT width;
	UINT height;
	D3DFORMAT format;
};

struct Th15SavedDeviceState {
	IDirect3DStateBlock9* block;
	IDirect3DSurface9* target;
	IDirect3DSurface9* depth;
	D3DVIEWPORT9 viewport;
	RECT scissor;
	DWORD scissor_test;
	D3DMATRIX world;
	D3DMATRIX view;
	D3DMATRIX projection;
};

struct Th15SavedAnmState {
	void* manager;
	BYTE render_state[th15_anm_render_state_size];
	DWORD queue_origin[2];
	void* clipping_camera;
	DWORD camera_aux;
	DWORD depth_write_gate;
	DWORD manual_clear;
};

struct Th15LayerTargetState {
	IDirect3DSurface9* target;
	IDirect3DSurface9* depth;
	D3DVIEWPORT9 viewport;
	RECT scissor;
	DWORD scissor_test;
};

struct Th15BlendSnapshot {
	DWORD enabled;
	DWORD color_write;
	DWORD source;
	DWORD destination;
	DWORD operation;
	DWORD separate_alpha;
	DWORD source_alpha;
	DWORD destination_alpha;
	DWORD operation_alpha;
};

struct Th15LayerState {
	Th15RenderTexture texture;
	unsigned int blend;
	bool effect;
	Th15BlendSnapshot effect_blend;
};

enum Th15BlendMode {
	Th15BlendOver,
	Th15BlendAdd,
	Th15BlendCover,
	Th15BlendSubtract,
	Th15BlendDestAlpha,
	Th15BlendMax,
	Th15BlendOther,
};

struct Th15DynamicOp {
	unsigned int kind;
	void* first;
	void* second;
};

struct Th15DynamicGroup {
	Th15SavedDeviceState device_state;
	Th15SavedAnmState anm_state;
	float shake[2];
};

struct Th15Primitive {
	D3DPRIMITIVETYPE type;
	UINT primitive_count;
	UINT start_vertex;
	UINT stride;
	bool vertex_buffer;
};

struct Th15ReplayBatch {
	IDirect3DStateBlock9* state;
	std::vector<BYTE> vertices;
	Th15Primitive primitive;
	D3DVIEWPORT9 viewport;
	RECT scissor;
	DWORD scissor_test;
	D3DMATRIX world;
	D3DMATRIX view;
	D3DMATRIX projection;
};

enum Th15RenderOpType {
	Th15OpGroupBegin,
	Th15OpDynamic,
	Th15OpGroupEnd,
	Th15OpStaticLayer,
	Th15OpEffectLayer,
	Th15OpTargetBase,
	Th15OpCompositionBatch,
};

struct Th15RenderOp {
	unsigned int type;
	unsigned int index;
};

struct Th15TargetBase {
	Th15RenderTexture image;
	IDirect3DSurface9* target;
	IDirect3DSurface9* depth;
	D3DVIEWPORT9 viewport;
	RECT scissor;
	DWORD scissor_test;
};

enum Th15DynamicKind {
	Th15DynamicTask,
	Th15DynamicAnmVm,
	Th15DynamicEnemyVm630,
	Th15DynamicEnemyVm28,
	Th15DynamicLaser,
};

static std::vector<Th15LayerState> th15_layer_pool;
static std::vector<Th15DynamicGroup> th15_dynamic_groups;
static std::vector<Th15ReplayBatch> th15_batch_pool;
static std::vector<Th15TargetBase> th15_target_pool;
static std::vector<IDirect3DStateBlock9*> th15_state_block_pool;
static IDirect3DStateBlock9* th15_scratch_state_block;
static Th15RenderTexture th15_full_frame;
static std::vector<Th15RenderOp> th15_render_ops;
static std::vector<Th15DynamicOp> th15_dynamic_ops;
static size_t th15_layer_count;
static size_t th15_replay_batch_count;
static size_t th15_target_count;
static size_t th15_state_block_count;
static unsigned int th15_active_layer;
static unsigned int th15_current_dynamic_group;
static bool th15_capture_active;
static bool th15_extra_replaying;
static bool th15_current_task_dynamic;
static bool th15_layer_active;
static bool th15_dynamic_group_active;
static bool th15_first_dynamic;
static bool th15_frame_failed;
static bool th15_hooks_ready;
static bool th15_render_cache_ready;
static bool th15_extra_draw_failed;
static bool th15_overlay_mask_capture;
static unsigned int th15_cache_width;
static unsigned int th15_cache_height;
static unsigned int th15_composition_depth;

enum Th15DrawGroup {
	Th15DrawGroupNone,
	Th15DrawGroupStatic,
	Th15DrawGroupDynamic,
};

static unsigned int th15_current_draw_group;

struct Th15CopyVertex {
	float x;
	float y;
	float z;
	float rhw;
	float u;
	float v;
};

static_assert(sizeof(Th15CopyVertex) == 24, "Th15CopyVertex must be XYZRHW + TEX1");

static void th15_release_texture(Th15RenderTexture& texture) {
	if (texture.surface != nullptr)
		texture.surface->Release();
	if (texture.texture != nullptr)
		texture.texture->Release();
	texture = {};
}

static bool th15_ensure_texture(IDirect3DDevice9* device, UINT width, UINT height,
	D3DFORMAT format, Th15RenderTexture& texture) {
	if (device == nullptr || width == 0 || height == 0)
		return false;
	if (texture.device == device && texture.texture != nullptr && texture.surface != nullptr &&
		texture.width == width && texture.height == height && texture.format == format) {
		return true;
	}

	th15_release_texture(texture);
	if (FAILED(device->CreateTexture(width, height, 1, D3DUSAGE_RENDERTARGET, format,
		D3DPOOL_DEFAULT, &texture.texture, nullptr))) {
		texture.texture = nullptr;
		return false;
	}
	if (FAILED(texture.texture->GetSurfaceLevel(0, &texture.surface))) {
		texture.texture->Release();
		texture.texture = nullptr;
		return false;
	}
	texture.device = device;
	texture.width = width;
	texture.height = height;
	texture.format = format;
	return true;
}

static void th15_release_saved_state(Th15SavedDeviceState& state) {
	if (state.target != nullptr)
		state.target->Release();
	if (state.depth != nullptr)
		state.depth->Release();
	state = {};
}

static IDirect3DStateBlock9* th15_acquire_state_block(IDirect3DDevice9* device) {
	IDirect3DStateBlock9* block = nullptr;
	if (th15_state_block_count < th15_state_block_pool.size()) {
		block = th15_state_block_pool[th15_state_block_count];
	} else if (device != nullptr &&
		SUCCEEDED(device->CreateStateBlock(D3DSBT_ALL, &block)) &&
		block != nullptr) {
		th15_state_block_pool.push_back(block);
	}
	if (block != nullptr)
		++th15_state_block_count;
	return block;
}

static bool th15_save_device_state(IDirect3DDevice9* device, Th15SavedDeviceState& state) {
	th15_release_saved_state(state);
	if (device == nullptr)
		return false;

	state.block = th15_acquire_state_block(device);
	if (state.block == nullptr ||
		FAILED(state.block->Capture())) {
		state = {};
		return false;
	}
	if (FAILED(device->GetRenderTarget(0, &state.target)) || state.target == nullptr) {
		th15_release_saved_state(state);
		return false;
	}
	device->GetDepthStencilSurface(&state.depth);
	device->GetViewport(&state.viewport);
	device->GetScissorRect(&state.scissor);
	device->GetRenderState(D3DRS_SCISSORTESTENABLE, &state.scissor_test);
	device->GetTransform(D3DTS_WORLD, &state.world);
	device->GetTransform(D3DTS_VIEW, &state.view);
	device->GetTransform(D3DTS_PROJECTION, &state.projection);
	return true;
}

static bool th15_save_scratch_device_state(IDirect3DDevice9* device,
	Th15SavedDeviceState& state) {
	th15_release_saved_state(state);
	if (device == nullptr)
		return false;
	if (th15_scratch_state_block == nullptr &&
		(FAILED(device->CreateStateBlock(D3DSBT_ALL, &th15_scratch_state_block)) ||
			th15_scratch_state_block == nullptr)) {
		return false;
	}
	state.block = th15_scratch_state_block;
	if (FAILED(state.block->Capture()) ||
		FAILED(device->GetRenderTarget(0, &state.target)) || state.target == nullptr) {
		th15_release_saved_state(state);
		return false;
	}
	device->GetDepthStencilSurface(&state.depth);
	device->GetViewport(&state.viewport);
	device->GetScissorRect(&state.scissor);
	device->GetRenderState(D3DRS_SCISSORTESTENABLE, &state.scissor_test);
	device->GetTransform(D3DTS_WORLD, &state.world);
	device->GetTransform(D3DTS_VIEW, &state.view);
	device->GetTransform(D3DTS_PROJECTION, &state.projection);
	return true;
}

static bool th15_apply_device_state(IDirect3DDevice9* device,
	const Th15SavedDeviceState& state) {
	if (device == nullptr)
		return false;
	if (state.block != nullptr && FAILED(state.block->Apply()))
		return false;
	return SUCCEEDED(device->SetRenderTarget(0, state.target)) &&
		SUCCEEDED(device->SetDepthStencilSurface(state.depth)) &&
		SUCCEEDED(device->SetViewport(&state.viewport)) &&
		SUCCEEDED(device->SetScissorRect(&state.scissor)) &&
		SUCCEEDED(device->SetRenderState(D3DRS_SCISSORTESTENABLE, state.scissor_test)) &&
		SUCCEEDED(device->SetTransform(D3DTS_WORLD, &state.world)) &&
		SUCCEEDED(device->SetTransform(D3DTS_VIEW, &state.view)) &&
		SUCCEEDED(device->SetTransform(D3DTS_PROJECTION, &state.projection));
}

// The original camera setup (0x44DEF0, object 0x4E7C68) also sets the sprite
// queue origin. Restoring the D3D view and projection alone misses that offset.
static void th15_save_anm_state(Th15SavedAnmState& state) {
	state = {};
	state.manager = *(void**)th15_sprite_manager;
	state.clipping_camera = *(void**)0x004E7EC0;
	state.camera_aux = *(DWORD*)0x004E7EC4;
	state.depth_write_gate = *(DWORD*)0x004E81E8;
	state.manual_clear = *(DWORD*)0x004E81E4;
	if (state.manager != nullptr) {
		memcpy(state.render_state, (const char*)state.manager + th15_anm_render_state,
			th15_anm_render_state_size);
		state.queue_origin[0] =
			*(DWORD*)((char*)state.manager + th15_anm_queue_origin_x);
		state.queue_origin[1] =
			*(DWORD*)((char*)state.manager + th15_anm_queue_origin_y);
	}
}

static void th15_restore_anm_state(const Th15SavedAnmState& state) {
	*(void**)0x004E7EC0 = state.clipping_camera;
	*(DWORD*)0x004E7EC4 = state.camera_aux;
	*(DWORD*)0x004E81E8 = state.depth_write_gate;
	*(DWORD*)0x004E81E4 = state.manual_clear;
	if (state.manager != nullptr) {
		memcpy((char*)state.manager + th15_anm_render_state, state.render_state,
			th15_anm_render_state_size);
		*(DWORD*)((char*)state.manager + th15_anm_queue_origin_x) =
			state.queue_origin[0];
		*(DWORD*)((char*)state.manager + th15_anm_queue_origin_y) =
			state.queue_origin[1];
	}
}

// The original draw consumes and clears the two shake offsets at 0x4E7E90.
// Diagnostics showed that reusing the cleared values left only the original picture
// displaced. Each dynamic group records its own offsets. Restore the caller's offsets
// after replay so the last group's shake cannot leak into the next frame.
static void th15_save_shake(float shake[2]) {
	shake[0] = *(float*)0x004E7E90;
	shake[1] = *(float*)0x004E7E94;
}

static void th15_restore_shake(const float shake[2]) {
	*(float*)0x004E7E90 = shake[0];
	*(float*)0x004E7E94 = shake[1];
}

static void th15_save_blend(IDirect3DDevice9* device, Th15BlendSnapshot& blend) {
	device->GetRenderState(D3DRS_ALPHABLENDENABLE, &blend.enabled);
	device->GetRenderState(D3DRS_COLORWRITEENABLE, &blend.color_write);
	device->GetRenderState(D3DRS_SRCBLEND, &blend.source);
	device->GetRenderState(D3DRS_DESTBLEND, &blend.destination);
	device->GetRenderState(D3DRS_BLENDOP, &blend.operation);
	device->GetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, &blend.separate_alpha);
	device->GetRenderState(D3DRS_SRCBLENDALPHA, &blend.source_alpha);
	device->GetRenderState(D3DRS_DESTBLENDALPHA, &blend.destination_alpha);
	device->GetRenderState(D3DRS_BLENDOPALPHA, &blend.operation_alpha);
}

static void th15_restore_blend(IDirect3DDevice9* device, const Th15BlendSnapshot& blend) {
	device->SetRenderState(D3DRS_ALPHABLENDENABLE, blend.enabled);
	device->SetRenderState(D3DRS_COLORWRITEENABLE, blend.color_write);
	device->SetRenderState(D3DRS_SRCBLEND, blend.source);
	device->SetRenderState(D3DRS_DESTBLEND, blend.destination);
	device->SetRenderState(D3DRS_BLENDOP, blend.operation);
	device->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, blend.separate_alpha);
	device->SetRenderState(D3DRS_SRCBLENDALPHA, blend.source_alpha);
	device->SetRenderState(D3DRS_DESTBLENDALPHA, blend.destination_alpha);
	device->SetRenderState(D3DRS_BLENDOPALPHA, blend.operation_alpha);
}

static Th15BlendMode th15_classify_blend(const Th15BlendSnapshot& blend) {
	if (blend.operation == D3DBLENDOP_MAX)
		return Th15BlendMax;
	if (blend.operation == D3DBLENDOP_REVSUBTRACT &&
		blend.source == D3DBLEND_SRCALPHA && blend.destination == D3DBLEND_ONE)
		return Th15BlendSubtract;
	if (blend.operation == D3DBLENDOP_ADD &&
		blend.source == D3DBLEND_DESTALPHA &&
		blend.destination == D3DBLEND_INVDESTALPHA)
		return Th15BlendDestAlpha;
	if (blend.enabled == FALSE ||
		(blend.source == D3DBLEND_ONE && blend.destination == D3DBLEND_ZERO &&
			blend.operation == D3DBLENDOP_ADD) ||
		(blend.source == D3DBLEND_INVDESTCOLOR &&
			blend.destination == D3DBLEND_SRCCOLOR &&
			blend.operation == D3DBLENDOP_ADD))
		return Th15BlendCover;
	if (blend.operation == D3DBLENDOP_ADD &&
		blend.source == D3DBLEND_SRCALPHA && blend.destination == D3DBLEND_INVSRCALPHA) {
		return Th15BlendOver;
	}
	if (blend.operation == D3DBLENDOP_ADD && blend.destination == D3DBLEND_ONE &&
		(blend.source == D3DBLEND_SRCALPHA || blend.source == D3DBLEND_ONE)) {
		return Th15BlendAdd;
	}
	return Th15BlendOther;
}

static void th15_apply_layer_blend(IDirect3DDevice9* device, Th15BlendMode mode,
	const Th15BlendSnapshot& original) {
	device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
	device->SetRenderState(D3DRS_COLORWRITEENABLE,
		D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN |
		D3DCOLORWRITEENABLE_BLUE | D3DCOLORWRITEENABLE_ALPHA);
	device->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
	device->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, TRUE);

	if (mode == Th15BlendOver) {
		device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
		device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
		device->SetRenderState(D3DRS_SRCBLENDALPHA, D3DBLEND_ONE);
		device->SetRenderState(D3DRS_DESTBLENDALPHA, D3DBLEND_INVSRCALPHA);
		device->SetRenderState(D3DRS_BLENDOPALPHA, D3DBLENDOP_ADD);
	} else if (mode == Th15BlendAdd) {
		device->SetRenderState(D3DRS_SRCBLEND, original.source);
		device->SetRenderState(D3DRS_DESTBLEND, original.destination);
		device->SetRenderState(D3DRS_SRCBLENDALPHA, D3DBLEND_ZERO);
		device->SetRenderState(D3DRS_DESTBLENDALPHA, D3DBLEND_ONE);
		device->SetRenderState(D3DRS_BLENDOPALPHA, D3DBLENDOP_ADD);
	} else if (mode == Th15BlendCover) {
		device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
		device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ZERO);
		device->SetRenderState(D3DRS_SRCBLENDALPHA, D3DBLEND_ONE);
		device->SetRenderState(D3DRS_DESTBLENDALPHA, D3DBLEND_ZERO);
		device->SetRenderState(D3DRS_BLENDOPALPHA, D3DBLENDOP_ADD);
	} else {
		th15_restore_blend(device, original);
	}
}

static HRESULT th15_submit_primitive(IDirect3DDevice9* device,
	const Th15Primitive& primitive, const void* vertices) {
	if (primitive.vertex_buffer) {
		return device->DrawPrimitive(primitive.type, primitive.start_vertex,
			primitive.primitive_count);
	}
	return device->DrawPrimitiveUP(primitive.type, primitive.primitive_count,
		vertices, primitive.stride);
}

struct Th15AlphaStageSnapshot {
	DWORD operation;
	DWORD argument1;
	DWORD argument2;
	D3DCOLOR texture_factor;
};

static HRESULT th15_draw_cover(IDirect3DDevice9* device,
	const Th15Primitive& primitive, const void* vertices,
	const Th15BlendSnapshot& blend) {
	Th15AlphaStageSnapshot stage = {};
	device->GetTextureStageState(0, D3DTSS_ALPHAOP, &stage.operation);
	device->GetTextureStageState(0, D3DTSS_ALPHAARG1, &stage.argument1);
	device->GetTextureStageState(0, D3DTSS_ALPHAARG2, &stage.argument2);
	device->GetRenderState(D3DRS_TEXTUREFACTOR, &stage.texture_factor);

	th15_apply_layer_blend(device, Th15BlendCover, blend);
	device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
	device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TFACTOR);
	device->SetRenderState(D3DRS_TEXTUREFACTOR, D3DCOLOR_ARGB(255, 255, 255, 255));
	const HRESULT result = th15_submit_primitive(device, primitive, vertices);
	if (FAILED(result))
		th15_frame_failed = true;

	device->SetTextureStageState(0, D3DTSS_ALPHAOP, stage.operation);
	device->SetTextureStageState(0, D3DTSS_ALPHAARG1, stage.argument1);
	device->SetTextureStageState(0, D3DTSS_ALPHAARG2, stage.argument2);
	device->SetRenderState(D3DRS_TEXTUREFACTOR, stage.texture_factor);
	th15_restore_blend(device, blend);
	return result;
}

static void th15_apply_effect_blend(IDirect3DDevice9* device, Th15BlendMode mode,
	const Th15BlendSnapshot& original) {
	device->SetRenderState(D3DRS_COLORWRITEENABLE,
		D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN |
		D3DCOLORWRITEENABLE_BLUE | D3DCOLORWRITEENABLE_ALPHA);
	device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
	device->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
	device->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, TRUE);
	if (mode == Th15BlendSubtract) {
		device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
		device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);
		device->SetRenderState(D3DRS_SRCBLENDALPHA, D3DBLEND_ZERO);
		device->SetRenderState(D3DRS_DESTBLENDALPHA, D3DBLEND_ONE);
		device->SetRenderState(D3DRS_BLENDOPALPHA, D3DBLENDOP_ADD);
	} else if (mode == Th15BlendDestAlpha) {
		device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
		device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ZERO);
		device->SetRenderState(D3DRS_SRCBLENDALPHA, D3DBLEND_ONE);
		device->SetRenderState(D3DRS_DESTBLENDALPHA, D3DBLEND_ZERO);
		device->SetRenderState(D3DRS_BLENDOPALPHA, D3DBLENDOP_ADD);
	} else if (mode == Th15BlendMax) {
		device->SetRenderState(D3DRS_SRCBLEND, original.source);
		device->SetRenderState(D3DRS_DESTBLEND, original.destination);
		device->SetRenderState(D3DRS_BLENDOP, original.operation);
		device->SetRenderState(D3DRS_SRCBLENDALPHA, D3DBLEND_ONE);
		device->SetRenderState(D3DRS_DESTBLENDALPHA, D3DBLEND_ZERO);
		device->SetRenderState(D3DRS_BLENDOPALPHA, D3DBLENDOP_ADD);
	} else {
		th15_restore_blend(device, original);
	}
}

static Th15LayerTargetState th15_active_layer_state;

static void th15_clear_frame_runtime() {
	for (size_t i = 0; i < th15_dynamic_groups.size(); ++i)
		th15_release_saved_state(th15_dynamic_groups[i].device_state);
	if (th15_active_layer_state.target != nullptr) {
		IDirect3DDevice9* device = d3d9_hooked_device();
		if (device != nullptr) {
			device->SetRenderTarget(0, th15_active_layer_state.target);
			device->SetDepthStencilSurface(th15_active_layer_state.depth);
			device->SetViewport(&th15_active_layer_state.viewport);
			device->SetScissorRect(&th15_active_layer_state.scissor);
			device->SetRenderState(D3DRS_SCISSORTESTENABLE,
				th15_active_layer_state.scissor_test);
		}
		th15_active_layer_state.target->Release();
	}
	if (th15_active_layer_state.depth != nullptr)
		th15_active_layer_state.depth->Release();
	th15_active_layer_state = {};
	for (size_t i = 0; i < th15_target_count && i < th15_target_pool.size(); ++i) {
		if (th15_target_pool[i].target != nullptr)
			th15_target_pool[i].target->Release();
		if (th15_target_pool[i].depth != nullptr)
			th15_target_pool[i].depth->Release();
		th15_target_pool[i].target = nullptr;
		th15_target_pool[i].depth = nullptr;
	}
	th15_render_ops.clear();
	th15_dynamic_ops.clear();
	th15_dynamic_groups.clear();
	th15_layer_count = 0;
	th15_replay_batch_count = 0;
	th15_target_count = 0;
	th15_state_block_count = 0;
	th15_active_layer = 0;
	th15_current_dynamic_group = 0;
	th15_current_task_dynamic = false;
	th15_current_draw_group = Th15DrawGroupNone;
	th15_layer_active = false;
	th15_dynamic_group_active = false;
	th15_extra_replaying = false;
	th15_first_dynamic = false;
	th15_frame_failed = false;
	th15_composition_depth = 0;
	th15_render_cache_ready = false;
	th15_extra_draw_failed = false;
	th15_overlay_mask_capture = false;
	th15_dynamic_vms.clear();
}

// Reset must release default-pool surfaces and any references to them held by saved
// state. A change of back-buffer dimensions also invalidates the cached layer sizes.
static void th15_release_render_resources() {
	th15_capture_active = false;
	th15_extra_replaying = false;
	th15_clear_frame_runtime();
	for (size_t i = 0; i < th15_layer_pool.size(); ++i)
		th15_release_texture(th15_layer_pool[i].texture);
	for (size_t i = 0; i < th15_target_pool.size(); ++i) {
		th15_release_texture(th15_target_pool[i].image);
		if (th15_target_pool[i].target != nullptr)
			th15_target_pool[i].target->Release();
		if (th15_target_pool[i].depth != nullptr)
			th15_target_pool[i].depth->Release();
	}
	th15_layer_pool.clear();
	th15_target_pool.clear();
	th15_batch_pool.clear();
	for (size_t i = 0; i < th15_state_block_pool.size(); ++i)
		th15_state_block_pool[i]->Release();
	th15_state_block_pool.clear();
	if (th15_scratch_state_block != nullptr)
		th15_scratch_state_block->Release();
	th15_scratch_state_block = nullptr;
	th15_release_texture(th15_full_frame);
	th15_cache_width = 0;
	th15_cache_height = 0;
}

static void th15_add_render_op(unsigned int type, unsigned int index) {
	Th15RenderOp op = {};
	op.type = type;
	op.index = index;
	th15_render_ops.push_back(op);
}

static HRESULT th15_copy_surface(IDirect3DDevice9* device,
	IDirect3DSurface9* source, IDirect3DSurface9* destination) {
	if (device == nullptr || source == nullptr || destination == nullptr)
		return E_FAIL;
	return device->StretchRect(source, nullptr, destination, nullptr, D3DTEXF_NONE);
}

static bool th15_composite_texture(IDirect3DDevice9* device,
	IDirect3DTexture9* texture, UINT width, UINT height, Th15BlendMode mode,
	const Th15BlendSnapshot* effect_blend) {
	Th15SavedDeviceState state = {};
	if (!th15_save_scratch_device_state(device, state))
		return false;

	D3DVIEWPORT9 viewport = { 0, 0, width, height, 0.0f, 1.0f };
	RECT scissor = { 0, 0, (LONG)width, (LONG)height };
	device->SetViewport(&viewport);
	device->SetScissorRect(&scissor);
	device->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
	device->SetRenderState(D3DRS_CLIPPING, FALSE);
	device->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
	device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
	device->SetRenderState(D3DRS_LIGHTING, FALSE);
	device->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
	device->SetRenderState(D3DRS_STENCILENABLE, FALSE);
	device->SetRenderState(D3DRS_FOGENABLE, FALSE);
	device->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
	device->SetRenderState(D3DRS_COLORWRITEENABLE,
		D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN |
		D3DCOLORWRITEENABLE_BLUE | D3DCOLORWRITEENABLE_ALPHA);
	device->SetTexture(0, nullptr);
	device->SetPixelShader(nullptr);
	device->SetVertexShader(nullptr);
	device->SetVertexDeclaration(nullptr);
	device->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);

	for (DWORD stage = 1; stage < 8; ++stage) {
		device->SetTexture(stage, nullptr);
		device->SetTextureStageState(stage, D3DTSS_COLOROP, D3DTOP_DISABLE);
		device->SetTextureStageState(stage, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
	}
	device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
	device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
	device->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
	device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
	device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
	device->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
	device->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
	device->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
	device->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
	if (effect_blend != nullptr) {
		device->SetRenderState(D3DRS_COLORWRITEENABLE, effect_blend->color_write);
		device->SetRenderState(D3DRS_ALPHABLENDENABLE, effect_blend->enabled);
		device->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE,
			effect_blend->separate_alpha);
		if (mode == Th15BlendSubtract) {
			device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
			device->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, TRUE);
			device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
			device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);
			device->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_REVSUBTRACT);
			device->SetRenderState(D3DRS_SRCBLENDALPHA, D3DBLEND_ZERO);
			device->SetRenderState(D3DRS_DESTBLENDALPHA, D3DBLEND_ONE);
			device->SetRenderState(D3DRS_BLENDOPALPHA, D3DBLENDOP_ADD);
		} else if (mode == Th15BlendDestAlpha) {
			device->SetRenderState(D3DRS_SRCBLEND, effect_blend->source);
			device->SetRenderState(D3DRS_DESTBLEND, effect_blend->destination);
			device->SetRenderState(D3DRS_BLENDOP, effect_blend->operation);
			device->SetRenderState(D3DRS_SRCBLENDALPHA,
				effect_blend->source_alpha);
			device->SetRenderState(D3DRS_DESTBLENDALPHA,
				effect_blend->destination_alpha);
			device->SetRenderState(D3DRS_BLENDOPALPHA,
				effect_blend->operation_alpha);
			device->SetRenderState(D3DRS_ALPHATESTENABLE, TRUE);
			device->SetRenderState(D3DRS_ALPHAFUNC, D3DCMP_GREATER);
			device->SetRenderState(D3DRS_ALPHAREF, 0);
		} else if (mode == Th15BlendMax) {
			device->SetRenderState(D3DRS_SRCBLEND, effect_blend->source);
			device->SetRenderState(D3DRS_DESTBLEND, effect_blend->destination);
			device->SetRenderState(D3DRS_BLENDOP, effect_blend->operation);
			device->SetRenderState(D3DRS_SRCBLENDALPHA,
				effect_blend->source_alpha);
			device->SetRenderState(D3DRS_DESTBLENDALPHA,
				effect_blend->destination_alpha);
			device->SetRenderState(D3DRS_BLENDOPALPHA,
				effect_blend->operation_alpha);
		} else {
			device->SetRenderState(D3DRS_SRCBLEND, effect_blend->source);
			device->SetRenderState(D3DRS_DESTBLEND, effect_blend->destination);
			device->SetRenderState(D3DRS_BLENDOP, effect_blend->operation);
			device->SetRenderState(D3DRS_SRCBLENDALPHA,
				effect_blend->source_alpha);
			device->SetRenderState(D3DRS_DESTBLENDALPHA,
				effect_blend->destination_alpha);
			device->SetRenderState(D3DRS_BLENDOPALPHA,
				effect_blend->operation_alpha);
		}
	} else {
		device->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, TRUE);
		device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
		device->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
		device->SetRenderState(D3DRS_SRCBLENDALPHA, D3DBLEND_ONE);
		device->SetRenderState(D3DRS_DESTBLENDALPHA, D3DBLEND_INVSRCALPHA);
		device->SetRenderState(D3DRS_BLENDOPALPHA, D3DBLENDOP_ADD);
		device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
		device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
	}

	device->SetTexture(0, texture);
	const float width_f = (float)width;
	const float height_f = (float)height;
	const Th15CopyVertex vertices[4] = {
		{ -0.5f, -0.5f, 0.5f, 1.0f, 0.0f, 0.0f },
		{ width_f - 0.5f, -0.5f, 0.5f, 1.0f, 1.0f, 0.0f },
		{ -0.5f, height_f - 0.5f, 0.5f, 1.0f, 0.0f, 1.0f },
		{ width_f - 0.5f, height_f - 0.5f, 0.5f, 1.0f, 1.0f, 1.0f },
	};
	const HRESULT result = device->DrawPrimitiveUP(
		D3DPT_TRIANGLESTRIP, 2, vertices, sizeof(Th15CopyVertex));
	const bool restored = th15_apply_device_state(device, state);
	th15_release_saved_state(state);
	return SUCCEEDED(result) && restored;
}

static bool th15_begin_static_layer(IDirect3DDevice9* device, Th15BlendMode mode,
	const Th15BlendSnapshot* effect_blend) {
	IDirect3DSurface9* target = nullptr;
	if (FAILED(device->GetRenderTarget(0, &target)) || target == nullptr)
		return false;
	D3DSURFACE_DESC desc = {};
	const HRESULT desc_result = target->GetDesc(&desc);
	target->Release();
	if (FAILED(desc_result))
		return false;

	if (th15_layer_count >= th15_layer_pool.size())
		th15_layer_pool.push_back({});
	Th15LayerState& layer = th15_layer_pool[th15_layer_count];
	if (!th15_ensure_texture(device, desc.Width, desc.Height, D3DFMT_A8R8G8B8,
		layer.texture)) {
		return false;
	}
	if (th15_active_layer_state.target != nullptr)
		th15_active_layer_state.target->Release();
	if (th15_active_layer_state.depth != nullptr)
		th15_active_layer_state.depth->Release();
	th15_active_layer_state = {};
	if (FAILED(device->GetRenderTarget(0, &th15_active_layer_state.target)) ||
		th15_active_layer_state.target == nullptr) {
		th15_frame_failed = true;
		return false;
	}
	const HRESULT depth_result = device->GetDepthStencilSurface(
		&th15_active_layer_state.depth);
	if (depth_result == D3DERR_NOTFOUND)
		th15_active_layer_state.depth = nullptr;
	bool saved = SUCCEEDED(depth_result) || depth_result == D3DERR_NOTFOUND;
	saved = SUCCEEDED(device->GetViewport(
		&th15_active_layer_state.viewport)) && saved;
	saved = SUCCEEDED(device->GetScissorRect(
		&th15_active_layer_state.scissor)) && saved;
	saved = SUCCEEDED(device->GetRenderState(D3DRS_SCISSORTESTENABLE,
		&th15_active_layer_state.scissor_test)) && saved;
	if (!saved) {
		th15_active_layer_state.target->Release();
		if (th15_active_layer_state.depth != nullptr)
			th15_active_layer_state.depth->Release();
		th15_active_layer_state = {};
		th15_frame_failed = true;
		return false;
	}

	RECT scissor = { 0, 0, (LONG)desc.Width, (LONG)desc.Height };
	D3DVIEWPORT9 viewport = { 0, 0, desc.Width, desc.Height, 0.0f, 1.0f };
	if (FAILED(device->SetRenderTarget(0, layer.texture.surface)) ||
		FAILED(device->SetDepthStencilSurface(th15_active_layer_state.depth))) {
		device->SetRenderTarget(0, th15_active_layer_state.target);
		device->SetDepthStencilSurface(th15_active_layer_state.depth);
		device->SetViewport(&th15_active_layer_state.viewport);
		device->SetScissorRect(&th15_active_layer_state.scissor);
		device->SetRenderState(D3DRS_SCISSORTESTENABLE,
			th15_active_layer_state.scissor_test);
		th15_active_layer_state.target->Release();
		if (th15_active_layer_state.depth != nullptr)
			th15_active_layer_state.depth->Release();
		th15_active_layer_state = {};
		th15_frame_failed = true;
		return false;
	}
	bool cleared = SUCCEEDED(device->SetViewport(&viewport)) &&
		SUCCEEDED(device->SetScissorRect(&scissor)) &&
		SUCCEEDED(device->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE)) &&
		SUCCEEDED(device->Clear(0, nullptr, D3DCLEAR_TARGET,
			D3DCOLOR_ARGB(0, 0, 0, 0), 1.0f, 0));
	cleared = SUCCEEDED(device->SetViewport(
		&th15_active_layer_state.viewport)) && cleared;
	cleared = SUCCEEDED(device->SetScissorRect(
		&th15_active_layer_state.scissor)) && cleared;
	cleared = SUCCEEDED(device->SetRenderState(D3DRS_SCISSORTESTENABLE,
		th15_active_layer_state.scissor_test)) && cleared;
	if (!cleared) {
		device->SetRenderTarget(0, th15_active_layer_state.target);
		device->SetDepthStencilSurface(th15_active_layer_state.depth);
		device->SetViewport(&th15_active_layer_state.viewport);
		device->SetScissorRect(&th15_active_layer_state.scissor);
		device->SetRenderState(D3DRS_SCISSORTESTENABLE,
			th15_active_layer_state.scissor_test);
		th15_active_layer_state.target->Release();
		if (th15_active_layer_state.depth != nullptr)
			th15_active_layer_state.depth->Release();
		th15_active_layer_state = {};
		th15_frame_failed = true;
		return false;
	}
	layer.blend = mode;
	layer.effect = effect_blend != nullptr;
	if (effect_blend != nullptr)
		layer.effect_blend = *effect_blend;
	th15_active_layer = (unsigned int)th15_layer_count++;
	th15_layer_active = true;
	return true;
}

static void th15_finish_static_layer(IDirect3DDevice9* device) {
	if (!th15_layer_active)
		return;
	Th15LayerState& layer = th15_layer_pool[th15_active_layer];

	D3DVIEWPORT9 end_viewport = {};
	RECT end_scissor = {};
	DWORD end_scissor_test = FALSE;
	IDirect3DSurface9* end_depth = nullptr;
	device->GetViewport(&end_viewport);
	device->GetScissorRect(&end_scissor);
	device->GetRenderState(D3DRS_SCISSORTESTENABLE, &end_scissor_test);
	const HRESULT depth_result = device->GetDepthStencilSurface(&end_depth);
	if (depth_result == D3DERR_NOTFOUND)
		end_depth = nullptr;
	bool restored = SUCCEEDED(depth_result) || depth_result == D3DERR_NOTFOUND;
	restored = SUCCEEDED(device->SetRenderTarget(
		0, th15_active_layer_state.target)) && restored;
	restored = SUCCEEDED(device->SetDepthStencilSurface(end_depth)) && restored;
	restored = SUCCEEDED(device->SetViewport(&end_viewport)) && restored;
	restored = SUCCEEDED(device->SetScissorRect(&end_scissor)) && restored;
	restored = SUCCEEDED(device->SetRenderState(
		D3DRS_SCISSORTESTENABLE, end_scissor_test)) && restored;
	if (!restored) {
		th15_frame_failed = true;
	}
	if (end_depth != nullptr)
		end_depth->Release();
	th15_active_layer_state.target->Release();
	if (th15_active_layer_state.depth != nullptr)
		th15_active_layer_state.depth->Release();
	th15_active_layer_state = {};
	if (!th15_composite_texture(device, layer.texture.texture, layer.texture.width,
		layer.texture.height, (Th15BlendMode)layer.blend,
		layer.effect ? &layer.effect_blend : nullptr)) {
		th15_frame_failed = true;
	}
	th15_add_render_op(layer.effect ? Th15OpEffectLayer : Th15OpStaticLayer,
		th15_active_layer);
	th15_layer_active = false;
}

static UINT th15_vertex_count(D3DPRIMITIVETYPE type, UINT primitives) {
	switch (type) {
	case D3DPT_POINTLIST:
		return primitives;
	case D3DPT_LINELIST:
		return primitives * 2;
	case D3DPT_LINESTRIP:
		return primitives == 0 ? 0 : primitives + 1;
	case D3DPT_TRIANGLELIST:
		return primitives * 3;
	case D3DPT_TRIANGLESTRIP:
	case D3DPT_TRIANGLEFAN:
		return primitives == 0 ? 0 : primitives + 2;
	default:
		return 0;
	}
}

// A menu can replace the scene camera or shrink the viewport before Present. Save
// the transforms and clipping at the draw that used them. DrawPrimitiveUP also needs
// a copy of its transient vertices, while DrawPrimitive uses the bound vertex buffer.
static void th15_record_replay_batch(IDirect3DDevice9* device,
	const Th15Primitive& primitive, const void* vertices) {
	if (!primitive.vertex_buffer && vertices == nullptr)
		return;
	if (th15_replay_batch_count >= th15_batch_pool.size())
		th15_batch_pool.push_back({});
	Th15ReplayBatch& batch = th15_batch_pool[th15_replay_batch_count];
	batch.state = th15_acquire_state_block(device);
	if (batch.state == nullptr || FAILED(batch.state->Capture())) {
		th15_frame_failed = true;
		return;
	}
	if (!primitive.vertex_buffer) {
		const UINT vertex_count = th15_vertex_count(
			primitive.type, primitive.primitive_count);
		const size_t byte_count = (size_t)vertex_count * primitive.stride;
		if (byte_count == 0) {
			th15_frame_failed = true;
			return;
		}
		batch.vertices.resize(byte_count);
		memcpy(batch.vertices.data(), vertices, byte_count);
	}
	batch.primitive = primitive;
	device->GetViewport(&batch.viewport);
	device->GetScissorRect(&batch.scissor);
	device->GetRenderState(D3DRS_SCISSORTESTENABLE, &batch.scissor_test);
	device->GetTransform(D3DTS_WORLD, &batch.world);
	device->GetTransform(D3DTS_VIEW, &batch.view);
	device->GetTransform(D3DTS_PROJECTION, &batch.projection);
	th15_add_render_op(Th15OpCompositionBatch,
		(unsigned int)th15_replay_batch_count);
	++th15_replay_batch_count;
}

static bool th15_draw_replay_batch(IDirect3DDevice9* device, unsigned int index) {
	if (index >= th15_replay_batch_count)
		return false;
	Th15ReplayBatch& batch = th15_batch_pool[index];
	if (batch.state == nullptr || FAILED(batch.state->Apply()))
		return false;
	device->SetViewport(&batch.viewport);
	device->SetScissorRect(&batch.scissor);
	device->SetRenderState(D3DRS_SCISSORTESTENABLE, batch.scissor_test);
	device->SetTransform(D3DTS_WORLD, &batch.world);
	device->SetTransform(D3DTS_VIEW, &batch.view);
	device->SetTransform(D3DTS_PROJECTION, &batch.projection);
	const void* vertices =
		batch.primitive.vertex_buffer ? nullptr : batch.vertices.data();
	return SUCCEEDED(th15_submit_primitive(device, batch.primitive, vertices));
}

static bool th15_dynamic_vm(void* vm) {
	return std::binary_search(th15_dynamic_vms.begin(), th15_dynamic_vms.end(), vm,
		[](void* left, void* right) { return (size_t)left < (size_t)right; });
}

static void th15_flush_sprite_queue() {
	void* manager = *(void**)th15_sprite_manager;
	if (manager != nullptr)
		th15_draw_sprite_queue(manager);
}

static bool th15_capture_target_base() {
	IDirect3DDevice9* device = d3d9_hooked_device();
	IDirect3DSurface9* target = nullptr;
	if (device == nullptr || FAILED(device->GetRenderTarget(0, &target)) ||
		target == nullptr) {
		return false;
	}
	D3DSURFACE_DESC desc = {};
	if (th15_target_count >= th15_target_pool.size())
		th15_target_pool.push_back({});
	Th15TargetBase& base = th15_target_pool[th15_target_count];
	if (FAILED(target->GetDesc(&desc)) ||
		!th15_ensure_texture(device, desc.Width, desc.Height, desc.Format,
		base.image) ||
		FAILED(th15_copy_surface(device, target, base.image.surface))) {
		target->Release();
		return false;
	}
	if (base.target != nullptr)
		base.target->Release();
	if (base.depth != nullptr)
		base.depth->Release();
	base.target = target;
	device->GetDepthStencilSurface(&base.depth);
	device->GetViewport(&base.viewport);
	device->GetScissorRect(&base.scissor);
	device->GetRenderState(D3DRS_SCISSORTESTENABLE, &base.scissor_test);
	th15_add_render_op(Th15OpTargetBase, (unsigned int)th15_target_count++);
	return true;
}

static void th15_finish_dynamic_group() {
	if (!th15_dynamic_group_active)
		return;
	th15_add_render_op(Th15OpGroupEnd, th15_current_dynamic_group);
	th15_dynamic_group_active = false;
	++th15_current_dynamic_group;
}

static void th15_close_dynamic_group() {
	if (th15_current_draw_group != Th15DrawGroupDynamic)
		return;
	th15_flush_sprite_queue();
	th15_finish_dynamic_group();
	th15_current_draw_group = th15_first_dynamic
		? Th15DrawGroupStatic
		: Th15DrawGroupNone;
}

static bool th15_begin_dynamic_group() {
	if (th15_dynamic_group_active)
		return true;
	if (th15_dynamic_groups.size() == th15_current_dynamic_group)
		th15_dynamic_groups.push_back({});
	Th15DynamicGroup& group = th15_dynamic_groups[th15_current_dynamic_group];
	if (!th15_save_device_state(d3d9_hooked_device(), group.device_state)) {
		th15_frame_failed = true;
		return false;
	}
	th15_save_anm_state(group.anm_state);
	th15_save_shake(group.shake);
	th15_add_render_op(Th15OpGroupBegin, th15_current_dynamic_group);
	th15_dynamic_group_active = true;
	return true;
}

static void th15_transition_to_static() {
	if (!th15_capture_active || th15_extra_replaying)
		return;
	if (th15_current_draw_group == Th15DrawGroupDynamic)
		th15_close_dynamic_group();
	if (th15_first_dynamic)
		th15_current_draw_group = Th15DrawGroupStatic;
}

static bool th15_prepare_dynamic_draw() {
	if (!th15_capture_active || th15_extra_replaying || th15_composition_depth != 0)
		return false;
	if (th15_current_draw_group == Th15DrawGroupStatic) {
		th15_flush_sprite_queue();
		th15_finish_static_layer(d3d9_hooked_device());
		th15_current_draw_group = Th15DrawGroupNone;
	} else if (th15_current_draw_group == Th15DrawGroupNone) {
		th15_flush_sprite_queue();
	}
	if (!th15_first_dynamic) {
		if (!th15_capture_target_base()) {
			th15_frame_failed = true;
			return false;
		}
		th15_first_dynamic = true;
	}
	if (!th15_begin_dynamic_group())
		return false;
	th15_current_draw_group = Th15DrawGroupDynamic;
	return true;
}

static void th15_add_dynamic_op(unsigned int kind, void* first, void* second) {
	if (!th15_prepare_dynamic_draw())
		return;
	Th15DynamicOp op = {};
	op.kind = kind;
	op.first = first;
	op.second = second;
	th15_render_ops.push_back({ Th15OpDynamic,
		(unsigned int)th15_dynamic_ops.size() });
	th15_dynamic_ops.push_back(op);
}

static void th15_begin_recorded_dynamic_task(void* callback, void* object) {
	if (!Config::InterpolatePlayerBody)
		return;
	th15_add_dynamic_op(Th15DynamicTask, callback, object);
	th15_current_task_dynamic = th15_dynamic_group_active;
}

static int th15_call_player_callback(void* callback, void* player) {
	char* object = (char*)player;
	float position[3];
	memcpy(position, object + 0x5FC, sizeof(position));
	const DWORD flag = *(DWORD*)(object + 0x2C);
	const int result = ((int(__thiscall*)(void*))callback)(player);
	memcpy(object + 0x5FC, position, sizeof(position));
	*(DWORD*)(object + 0x2C) = flag;
	return result;
}

// The target switches at priorities 14/24/41/54 precede composition at 15/25/42/55.
// Flush queued sprites before crossing a boundary or they land on the next target.
// Priority 82 closes capture after the original callback has drawn.
static bool th15_render_target_switch(unsigned int priority) {
	return priority == 14 || priority == 24 || priority == 41 || priority == 54;
}

static bool th15_render_composition(unsigned int priority) {
	return priority == 15 || priority == 25 || priority == 42 || priority == 55;
}

static void th15_finish_current_content() {
	th15_close_dynamic_group();
	th15_flush_sprite_queue();
	if (th15_layer_active)
		th15_finish_static_layer(d3d9_hooked_device());
	th15_current_draw_group = Th15DrawGroupNone;
}

static void th15_finish_default_frame();

static int __fastcall th15_task_call_dispatch(void* task_address) {
	char* task = (char*)task_address;
	const unsigned int priority = *(unsigned int*)task;
	void* callback = *(void**)(task + 8);
	void* object = *(void**)(task + 0x24);
	if (callback == nullptr)
		return 0;

	if (!th15_capture_active || th15_extra_replaying)
		return ((int(__thiscall*)(void*))callback)(object);

	if (priority == 82) {
		th15_finish_current_content();
		const int result = ((int(__thiscall*)(void*))callback)(object);
		th15_finish_default_frame();
		return result;
	}

	if (th15_render_target_switch(priority)) {
		th15_finish_current_content();
		const int result = ((int(__thiscall*)(void*))callback)(object);
		if (th15_first_dynamic) {
			if (!th15_capture_target_base())
				th15_frame_failed = true;
			th15_current_draw_group = Th15DrawGroupStatic;
		}
		return result;
	}

	if (th15_render_composition(priority)) {
		th15_finish_current_content();
		const int result = ((int(__thiscall*)(void*))callback)(object);
		if (th15_first_dynamic)
			th15_current_draw_group = Th15DrawGroupStatic;
		return result;
	}

	if (priority == 28 && callback == (void*)0x004559D0) {
		th15_begin_recorded_dynamic_task(callback, object);
		const int result = ((int(__thiscall*)(void*))callback)(object);
		th15_current_task_dynamic = false;
		th15_transition_to_static();
		return result;
	}

	th15_transition_to_static();
	return ((int(__thiscall*)(void*))callback)(object);
}

static __declspec(naked) void th15_task_call_hook() {
	__asm {
		mov edx, ecx
		mov ecx, edi
		jmp th15_task_call_dispatch
	}
}

static void th15_mark_anm_vm(void* manager, void* vm) {
	if (!th15_capture_active || th15_extra_replaying || th15_current_task_dynamic ||
		th15_composition_depth != 0)
		return;
	if (th15_dynamic_vm(vm))
		th15_add_dynamic_op(Th15DynamicAnmVm, manager, vm);
	else
		th15_transition_to_static();
}

static int __fastcall th15_anm_vm_bridge(void* manager, void*, void* vm) {
	th15_mark_anm_vm(manager, vm);
	// Keep the transition mask and its pattern together in one static layer. Flush
	// on both sides of the VM draw so adjacent sprites stay outside the mask.
	if (th15_capture_active && th15_first_dynamic && !th15_extra_replaying &&
		!th15_overlay_mask_capture && th15_composition_depth == 0 &&
		th15_current_draw_group == Th15DrawGroupStatic &&
		*(DWORD*)((char*)vm + 0x5D4) == 1) {
		void* block = *(void**)((char*)vm + 0x5C4);
		const DWORD mode = block != nullptr
			? *(DWORD*)((char*)block + 0x1E28)
			: 0xFFFFFFFFu;
		if (mode == 2 || (mode == 0 && *(DWORD*)0x004E78CC == 21)) {
			IDirect3DDevice9* device = d3d9_hooked_device();
			th15_flush_sprite_queue();
			th15_finish_static_layer(device);
			const bool started =
				th15_begin_static_layer(device, Th15BlendOver, nullptr);
			if (!started)
				th15_frame_failed = true;
			th15_overlay_mask_capture = true;
			const int result =
				((int(__thiscall*)(void*, void*))0x004817D0)(manager, vm);
			th15_flush_sprite_queue();
			th15_overlay_mask_capture = false;
			if (started)
				th15_finish_static_layer(device);
			th15_current_draw_group = Th15DrawGroupStatic;
			return result;
		}
	}
	return ((int(__thiscall*)(void*, void*))0x004817D0)(manager, vm);
}

static void th15_mark_enemy_vm(void* manager, void* vm, size_t bullet_offset) {
	if (!th15_capture_active || th15_extra_replaying || th15_current_task_dynamic ||
		th15_composition_depth != 0 ||
		!Config::InterpolateBulletsAndLasers || th15_bullets_held()) {
		if (th15_capture_active && !th15_extra_replaying &&
			!th15_current_task_dynamic && th15_composition_depth == 0)
			th15_transition_to_static();
		return;
	}
	char* bullet = (char*)vm - bullet_offset;
	const float factor = th15_bullet_step_factor(
		*(unsigned short*)(bullet + th15_bullet_state),
		*(unsigned int*)(bullet + th15_bullet_flags));
	if (factor == 0.0f) {
		th15_transition_to_static();
		return;
	}
	th15_add_dynamic_op(bullet_offset == 0x630
		? Th15DynamicEnemyVm630
		: Th15DynamicEnemyVm28, manager, vm);
}

static int __fastcall th15_enemy_vm_630_bridge(void* manager, void*, void* vm) {
	th15_mark_enemy_vm(manager, vm, 0x630);
	return ((int(__thiscall*)(void*, void*))0x004817D0)(manager, vm);
}

static int __fastcall th15_enemy_vm_28_bridge(void* manager, void*, void* vm) {
	th15_mark_enemy_vm(manager, vm, 0x28);
	return ((int(__thiscall*)(void*, void*))0x004817D0)(manager, vm);
}

static void th15_mark_laser(void* laser) {
	if (!th15_capture_active || th15_extra_replaying || th15_current_task_dynamic ||
		th15_composition_depth != 0)
		return;
	if (Config::InterpolateBulletsAndLasers && th15_laser_layout(laser) != nullptr)
		th15_add_dynamic_op(Th15DynamicLaser, laser, nullptr);
	else
		th15_transition_to_static();
}

static int __fastcall th15_laser_draw_bridge(void* laser) {
	if (!th15_extra_replaying) {
		th15_mark_laser(laser);
		return ((int(__thiscall*)(void*))(*(void***)laser)[5])(laser);
	}

	const void* vtable = *(void**)laser;
	const size_t offsets_line[] = { 2348, 3892, 5436 };
	const size_t offsets_infinite[] = { 2384, 3928 };
	const size_t* offsets = nullptr;
	size_t count = 0;
	if (vtable == (const void*)0x004CC964) {
		offsets = offsets_line;
		count = _countof(offsets_line);
	} else if (vtable == (const void*)0x004CC8F8) {
		offsets = offsets_infinite;
		count = _countof(offsets_infinite);
	}

	float positions[5][3] = {};
	for (size_t i = 0; i < count; ++i) {
		memcpy(positions[i], (char*)laser + offsets[i] + 0x38, sizeof(positions[i]));
	}
	DWORD first_flag = 0;
	float first_angle = 0.0f;
	if (count != 0) {
		first_flag = *(DWORD*)((char*)laser + offsets[0] + 0x18);
		first_angle = *(float*)((char*)laser + offsets[0] + 0x4C);
	}

	const int result =
		((int(__thiscall*)(void*))(*(void***)laser)[5])(laser);

	for (size_t i = 0; i < count; ++i) {
		memcpy((char*)laser + offsets[i] + 0x38, positions[i], sizeof(positions[i]));
	}
	if (count != 0) {
		*(DWORD*)((char*)laser + offsets[0] + 0x18) = first_flag;
		*(float*)((char*)laser + offsets[0] + 0x4C) = first_angle;
	}
	return result;
}

static __declspec(naked) void th15_laser_draw_hook() {
	__asm {
		push esi
		mov esi, ecx
		call th15_laser_draw_bridge
		mov ecx, esi
		pop esi
		push 004419B4h
		ret
	}
}

static int __fastcall th15_composition_vm_bridge(void* manager, void*, void* vm) {
	const bool capture = th15_capture_active && !th15_extra_replaying;
	if (capture) {
		th15_finish_current_content();
		th15_flush_sprite_queue();
		++th15_composition_depth;
	}
	const int result = ((int(__thiscall*)(void*, void*))0x004817D0)(manager, vm);
	if (capture) {
		th15_flush_sprite_queue();
		--th15_composition_depth;
		if (th15_first_dynamic)
			th15_current_draw_group = Th15DrawGroupStatic;
	}
	return result;
}

static HRESULT th15_handle_primitive(IDirect3DDevice9* device,
	const Th15Primitive& primitive, const void* vertices) {
	if (th15_extra_replaying) {
		const HRESULT result = th15_submit_primitive(device, primitive, vertices);
		if (FAILED(result))
			th15_extra_draw_failed = true;
		return result;
	}
	if (!th15_capture_active)
		return th15_submit_primitive(device, primitive, vertices);

	if (th15_overlay_mask_capture ||
		(th15_composition_depth == 0 &&
			th15_current_draw_group == Th15DrawGroupDynamic)) {
		const HRESULT result = th15_submit_primitive(device, primitive, vertices);
		if (FAILED(result))
			th15_frame_failed = true;
		return result;
	}

	if (th15_composition_depth != 0) {
		if (th15_first_dynamic)
			th15_record_replay_batch(device, primitive, vertices);
		const HRESULT result = th15_submit_primitive(device, primitive, vertices);
		if (FAILED(result))
			th15_frame_failed = true;
		return result;
	}

	if (th15_current_draw_group != Th15DrawGroupStatic || !th15_first_dynamic)
		return th15_submit_primitive(device, primitive, vertices);

	Th15BlendSnapshot blend = {};
	th15_save_blend(device, blend);
	const Th15BlendMode mode = th15_classify_blend(blend);
	// These effects depend on the destination or on a distinct blend equation.
	// Keep their blend state with the layer for composition at its original depth.
	const bool independent = mode == Th15BlendSubtract ||
		mode == Th15BlendDestAlpha || mode == Th15BlendMax ||
		mode == Th15BlendOther;
	if (independent) {
		if (th15_layer_active &&
			(!th15_layer_pool[th15_active_layer].effect ||
				th15_layer_pool[th15_active_layer].blend != (unsigned int)mode ||
				memcmp(&th15_layer_pool[th15_active_layer].effect_blend, &blend,
					sizeof(blend)) != 0)) {
			th15_finish_static_layer(device);
		}
		if (!th15_layer_active && !th15_begin_static_layer(device, mode, &blend)) {
			th15_frame_failed = true;
			return th15_submit_primitive(device, primitive, vertices);
		}
		th15_apply_effect_blend(device, mode, blend);
		const HRESULT result = th15_submit_primitive(device, primitive, vertices);
		if (FAILED(result))
			th15_frame_failed = true;
		th15_restore_blend(device, blend);
		return result;
	}

	if (th15_layer_active && th15_layer_pool[th15_active_layer].effect)
		th15_finish_static_layer(device);
	if (!th15_layer_active && !th15_begin_static_layer(device, mode, nullptr)) {
		th15_frame_failed = true;
		return th15_submit_primitive(device, primitive, vertices);
	}

	if (mode == Th15BlendCover)
		return th15_draw_cover(device, primitive, vertices, blend);
	th15_apply_layer_blend(device, mode, blend);
	const HRESULT result = th15_submit_primitive(device, primitive, vertices);
	if (FAILED(result))
		th15_frame_failed = true;
	th15_restore_blend(device, blend);
	return result;
}

static HRESULT __stdcall th15_draw_primitive_up_hook(IDirect3DDevice9* device,
	D3DPRIMITIVETYPE type, UINT primitives, const void* vertices, UINT stride) {
	const Th15Primitive primitive = { type, primitives, 0, stride, false };
	return th15_handle_primitive(device, primitive, vertices);
}

static HRESULT __stdcall th15_draw_primitive_hook(IDirect3DDevice9* device,
	D3DPRIMITIVETYPE type, UINT start_vertex, UINT primitive_count) {
	const Th15Primitive primitive = { type, primitive_count, start_vertex, 0, true };
	return th15_handle_primitive(device, primitive, nullptr);
}

static bool th15_cache_should_run() {
	return Limiter::PresentRate() > Limiter::game_fps && Limiter::InterpolationAllowed();
}

static void th15_begin_capture_frame() {
	IDirect3DDevice9* device = d3d9_hooked_device();
	IDirect3DSurface9* back_buffer = nullptr;
	D3DSURFACE_DESC desc = {};
	if (device != nullptr &&
		SUCCEEDED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back_buffer)) &&
		back_buffer != nullptr) {
		back_buffer->GetDesc(&desc);
		back_buffer->Release();
	}

	if (desc.Width != 0 && desc.Height != 0 &&
		(desc.Width != th15_cache_width || desc.Height != th15_cache_height)) {
		th15_release_render_resources();
		th15_cache_width = desc.Width;
		th15_cache_height = desc.Height;
	} else {
		th15_clear_frame_runtime();
	}

	th15_capture_active = device != nullptr && th15_hooks_ready && th15_cache_should_run();
}

static bool th15_capture_full_frame() {
	IDirect3DDevice9* device = d3d9_hooked_device();
	IDirect3DSurface9* target = nullptr;
	if (device == nullptr || FAILED(device->GetRenderTarget(0, &target)) ||
		target == nullptr) {
		return false;
	}
	D3DSURFACE_DESC desc = {};
	const bool result = SUCCEEDED(target->GetDesc(&desc)) &&
		th15_ensure_texture(device, desc.Width, desc.Height, desc.Format,
			th15_full_frame) &&
		SUCCEEDED(th15_copy_surface(device, target, th15_full_frame.surface));
	target->Release();
	return result;
}

static void th15_finish_default_frame() {
	if (!th15_capture_active)
		return;
	th15_finish_current_content();
	// Without dynamic draws the final image alone is sufficient. Once a dynamic
	// object has been drawn, reusing that image would also keep its old position.
	// A failed capture or an unfinished composition invalidates the entire frame.
	bool ready = !th15_frame_failed && th15_composition_depth == 0;
	if (!th15_first_dynamic)
		ready = ready && th15_capture_full_frame();
	else
		ready = ready && th15_target_count != 0 && !th15_render_ops.empty();
	th15_render_cache_ready = ready;
	th15_capture_active = false;
}

static void th15_replay_dynamic_op(const Th15DynamicOp& op) {
	switch (op.kind) {
	case Th15DynamicTask:
		th15_call_player_callback(op.first, op.second);
		break;
	case Th15DynamicAnmVm:
		((int(__thiscall*)(void*, void*))0x004817D0)(op.first, op.second);
		break;
	case Th15DynamicEnemyVm630:
	case Th15DynamicEnemyVm28: {
		char* vm = (char*)op.second;
		const size_t offset = op.kind == Th15DynamicEnemyVm630 ? 0x630 : 0x28;
		char* bullet = vm - offset;
		float saved[3];
		const float* position = (const float*)(bullet + th15_bullet_position);
		float* vm_position = (float*)(vm + (op.kind == Th15DynamicEnemyVm630
			? 0x38
			: th15_object_position));
		for (int axis = 0; axis < 3; ++axis) {
			saved[axis] = vm_position[axis];
			vm_position[axis] = position[axis];
		}
		((int(__thiscall*)(void*, void*))0x004817D0)(op.first, op.second);
		for (int axis = 0; axis < 3; ++axis)
			vm_position[axis] = saved[axis];
		break;
	}
	case Th15DynamicLaser:
		th15_laser_draw_bridge(op.first);
		break;
	}
}

// Static content can cover a moving object or feed a later composition pass.
// Preserve the original interleaving, including the target contents that preceded
// each group. Drawing all moving objects last would put them above foreground UI.
static bool th15_replay_ordered(IDirect3DDevice9* device) {
	for (size_t i = 0; i < th15_render_ops.size(); ++i) {
		const Th15RenderOp& op = th15_render_ops[i];
		if (op.type == Th15OpTargetBase) {
			if (op.index >= th15_target_count)
				return false;
			Th15TargetBase& base = th15_target_pool[op.index];
			if (base.target == nullptr ||
				FAILED(device->SetRenderTarget(0, base.target)) ||
				FAILED(device->SetDepthStencilSurface(base.depth))) {
				return false;
			}
			device->SetViewport(&base.viewport);
			device->SetScissorRect(&base.scissor);
			device->SetRenderState(D3DRS_SCISSORTESTENABLE, base.scissor_test);
			if (FAILED(th15_copy_surface(device, base.image.surface, base.target)))
				return false;
		} else if (op.type == Th15OpGroupBegin) {
			if (op.index >= th15_dynamic_groups.size())
				return false;
			Th15DynamicGroup& group = th15_dynamic_groups[op.index];
			if (!th15_apply_device_state(device, group.device_state))
				return false;
			th15_restore_anm_state(group.anm_state);
			th15_restore_shake(group.shake);
		} else if (op.type == Th15OpDynamic) {
			if (op.index >= th15_dynamic_ops.size())
				return false;
			th15_replay_dynamic_op(th15_dynamic_ops[op.index]);
		} else if (op.type == Th15OpGroupEnd) {
			th15_flush_sprite_queue();
		} else if (op.type == Th15OpStaticLayer || op.type == Th15OpEffectLayer) {
			if (op.index >= th15_layer_count)
				return false;
			Th15LayerState& layer = th15_layer_pool[op.index];
			if (!th15_composite_texture(device, layer.texture.texture,
				layer.texture.width, layer.texture.height,
				(Th15BlendMode)layer.blend,
				op.type == Th15OpEffectLayer ? &layer.effect_blend : nullptr)) {
				return false;
			}
		} else if (op.type == Th15OpCompositionBatch) {
			if (!th15_draw_replay_batch(device, op.index))
				return false;
		}
	}
	return true;
}

static void th15_render_hook() {
	th15_begin_capture_frame();
	// Sample the player, options and shots after the update and before recording
	// their draws. Extra presentations must never feed projected positions back
	// into the next motion sample.
	th15_player_measure();
	// The tool's frame is built by now (it runs from the scene update's return, before this) but
	// not drawn yet (that happens on the return of the render below): the point to watch it from
	ToolState::WatchFrameReady(th15_tool_frame_address, th15_tool_draw_address);
	th15_render_objects();
}

// Diagnostics: press U to write the presentation timing of the last frames to oilp_diag.txt
static const unsigned int th15_diag_frames_max = 300;
static const unsigned int th15_diag_presents_max = 8;
struct Th15DiagFrame {
	LARGE_INTEGER base;                                      // the game's own present of the frame
	unsigned int presents;
	LARGE_INTEGER present_time[th15_diag_presents_max];      // when each presentation happened
};
static Th15DiagFrame th15_diag_frames[th15_diag_frames_max];
static unsigned int th15_diag_count;

static LARGE_INTEGER th15_perf_freq;

// Set by th15_install_bullet_pixel_snapping (defined further down): 4 when the four frndint were
// replaced, -1 when a site did not match. Only the dump reads it.
static int th15_pixel_snapping_patched;

void th15_diag_dump() {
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

	unsigned int count = th15_diag_count < th15_diag_frames_max ? th15_diag_count : th15_diag_frames_max;
	unsigned int start = th15_diag_count < th15_diag_frames_max ? 0 : th15_diag_count % th15_diag_frames_max;

	fprintf(file, "oilp frame interpolation diagnostics\n");
	fprintf(file, "logic frame rate: %.2f, configured presentation rate: %.2f\n",
		Limiter::game_fps, Limiter::PresentRate());
	fprintf(file, "frames recorded: %u\n", count);
	fprintf(file, "bullets: %u in play, %u projected forward (last game frame)\n",
		th15_bullets_in_play, th15_bullets_moved);
	fprintf(file, "player: %u sprite(s) moved (the player, its options and its shots)\n",
		(unsigned int)th15_tracked_count);
	fprintf(file, "player: %u sprite(s) this frame had no movement record (should stay 0)\n",
		th15_sprites_untracked);
	fprintf(file, "player movement: up to %.2f px per frame since the last dump\n",
		th15_player_movement);
	th15_player_movement = 0.0f;
	fprintf(file, "pixel snapping: conditional bullet path %d, draw at 0x47DBA0 holds %02X\n",
		th15_pixel_snapping_patched, *(unsigned char*)0x0047DBA0);
	fprintf(file, "lasers: %u straight laser(s) in play (the curve ones are left alone)\n",
		th15_lasers_seen);

	double presents = 0.0;
	double first = 0.0;
	double last = 0.0;
	for (unsigned int i = 0; i < count; ++i) {
		const Th15DiagFrame& frame = th15_diag_frames[(start + i) % th15_diag_frames_max];
		fprintf(file, "frame %4u: %u present(s)", i, frame.presents);
		for (unsigned int p = 0; p < frame.presents && p < th15_diag_presents_max; ++p)
			fprintf(file, " [%u] %.2fms", p,
				(double)(frame.present_time[p].QuadPart - frame.base.QuadPart) * 1000.0 / (double)th15_perf_freq.QuadPart);
		fprintf(file, "\n");
		presents += frame.presents;
		if (i == 0)
			first = (double)frame.base.QuadPart;
		last = (double)frame.base.QuadPart;
	}
	if (last > first)
		fprintf(file, "average: %.3f presents per frame, %.1f presentations per second\n",
			presents / (double)count, presents * (double)th15_perf_freq.QuadPart / (last - first));

	fclose(file);
	printf("Wrote oilp_diag.txt\n");
}

// 外推帧只还原默认帧保存的目标层，再调用记录下来的动态对象绘制函数。
// 舞台、背景、文字和界面不会在这里重新遍历，工具叠加层通过原来的返回入口单独重画。
static bool th15_extra_presentation(float t) {
	IDirect3DDevice9* device = d3d9_hooked_device();
	if (device == nullptr || !th15_render_cache_ready)
		return false;

	Th15SavedDeviceState enter_state = {};
	if (!th15_save_device_state(device, enter_state))
		return false;
	Th15SavedAnmState enter_anm = {};
	float enter_shake[2];
	th15_save_anm_state(enter_anm);
	th15_save_shake(enter_shake);
	if (FAILED(device->BeginScene())) {
		th15_release_saved_state(enter_state);
		return false;
	}

	th15_extra_replaying = true;
	th15_extra_draw_failed = false;
	th15_reset_sprite_queue();
	*(DWORD*)0x004E81E4 = 0xFF;
	th15_prepare_render((void*)0x004E77D0);
	bool ok = true;
	if (th15_first_dynamic) {
		if (Config::InterpolateBulletsAndLasers)
			th15_bullets_advance(t);
		th15_player_advance(t);
		if (Config::InterpolateBulletsAndLasers)
			th15_lasers_advance(t);
		InterpolationDiag::Report(
			Config::InterpolatePlayerBody && th15_tracked_count != 0 ? 1u : 0u,
			Config::InterpolatePlayerBody ? th15_options_live : 0u,
			Config::InterpolatePlayerShots ? th15_shots_live : 0u,
			Config::InterpolateBulletsAndLasers ? th15_bullets_moved : 0u,
			Config::InterpolateBulletsAndLasers ? th15_lasers_projected : 0u);
		ok = th15_replay_ordered(device) && !th15_extra_draw_failed;
		// A failed batch can leave every projected group live. Undo them before
		// testing success, including on the path that skips Present.
		th15_lasers_undo();
		th15_player_undo();
		th15_bullets_undo();
	} else {
		IDirect3DSurface9* back_buffer = nullptr;
		if (SUCCEEDED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO,
			&back_buffer)) && back_buffer != nullptr) {
			ok = SUCCEEDED(device->SetRenderTarget(0, back_buffer)) &&
				SUCCEEDED(device->SetDepthStencilSurface(nullptr)) &&
				SUCCEEDED(th15_copy_surface(device, th15_full_frame.surface,
					back_buffer));
			back_buffer->Release();
		} else {
			ok = false;
		}
	}

	ok = ok && !th15_extra_draw_failed;
	ok = th15_apply_device_state(device, enter_state) && ok;
	th15_release_saved_state(enter_state);
	th15_restore_anm_state(enter_anm);
	th15_restore_shake(enter_shake);
	th15_extra_replaying = false;
	if (ok) {
		ToolState::ReadyToDraw();
		((void(*)())th15_tool_draw_address)();
	}

	device->SetTexture(0, nullptr);
	if (FAILED(device->EndScene()))
		ok = false;

	if (!ok)
		return false;
	// The original Present goes through the tool hooks once per game frame. The
	// overlay has already been redrawn above, so bypass those hooks on extras.
	d3d9_present_bypassing_hooks();
	overlay_mark_presentation();
	return true;
}

// Presents the frame the game just drew, and then the extra presentations the config asked for.
// This is what the game's own present call runs instead of: the call is replaced with a call to
// this, and the present the game sets up after it (pushing the arguments and calling the device)
// is skipped over, so the game ends up right after its own present call again, with the result in
// eax where its code expects it.
static HRESULT th15_present_hook() {
	IDirect3DDevice9* device = d3d9_hooked_device();
	if (device == nullptr)
		return E_FAIL;

	static bool freq_queried = false;
	if (!freq_queried) {
		freq_queried = true;
		QueryPerformanceFrequency(&th15_perf_freq);
	}

	LARGE_INTEGER base;
	QueryPerformanceCounter(&base);

	// The game's own presentation of this frame, through the device it drew with, so that the
	// hooks the user's tools have on it still see it
	HRESULT result = d3d9_present_frame(device);
	overlay_mark_presentation();

	// The game's own work of this frame ends here as far as the overlay is concerned - everything
	// below is the patch presenting the same frame again
	Limiter::MarkFrameWorkEnd();

	// The tool has drawn its frame by now: the other half of watching for its frame state
	ToolState::WatchFrameDrawn();

	unsigned int presents = 1;
	LARGE_INTEGER present_time[th15_diag_presents_max];
	present_time[0] = base;

	double rate = Limiter::PresentRate();
	// Nothing more to present if the presentation that just happened failed (a lost device, for
	// example) - the game's own code right after this handles that
	if (SUCCEEDED(result) && rate > 0.0 && Limiter::game_fps > 0.0 && Limiter::InterpolationAllowed()) {
		static bool rate_printed = false;
		if (!rate_printed) {
			rate_printed = true;
			printf("Frame interpolation: %.1f presentations per second (%.2f per game frame)\n",
				rate, rate / Limiter::game_fps);
		}

		// How many presentations this frame gets. The game's own present is one of them, and the
		// fraction is carried over to the next frame, so a rate that isn't a multiple of the game's
		// frame rate still averages out ("*144" with 60fps logic presents 2 and 3 alternately).
		// How many presentations this frame gets, and how far apart they sit: the limiter works
		// both out (see Limiter::ExtraPresentations), carrying a rate that is not a multiple of
		// the game's frame rate over from frame to frame, so every game behaves the same way here
		LARGE_INTEGER spacing;
		unsigned int extras = Limiter::ExtraPresentations(rate, spacing);
		LARGE_INTEGER frame_wait = Limiter::FrameWait();
		if (extras > 0 && spacing.QuadPart > 0) {
			// The presentations can't run past the end of the frame either - the limiter's
			// schedule is absolute, so a frame that overruns is a frame the game falls behind
			// on. The cached extra frame still has to compose its dynamic layers, so it keeps
			// the same deadline check.
			LARGE_INTEGER frame_start = Limiter::FrameStart();
			LARGE_INTEGER frame_work = Limiter::FrameWork();
			bool has_deadline = frame_start.QuadPart > 0 && frame_work.QuadPart > 0;
			LARGE_INTEGER deadline;
			deadline.QuadPart = frame_start.QuadPart + frame_wait.QuadPart;

			for (unsigned int k = 1; k <= extras; ++k) {
				LARGE_INTEGER target;
				target.QuadPart = base.QuadPart + spacing.QuadPart * (LONGLONG)k;
				if (has_deadline && target.QuadPart + frame_work.QuadPart > deadline.QuadPart)
					continue;

				Limiter::WaitUntil(target);

				// Where this presentation sits between the game's own one and the next one:
				// the frames of one game frame are spread evenly over it, so the k-th of
				// extras + 1 of them draws the state k/(extras + 1) frames along (stage 1)
				if (presents < th15_diag_presents_max)
					QueryPerformanceCounter(&present_time[presents]);
				if (!th15_extra_presentation((float)k / (float)(extras + 1)))
					break;
				++presents;
			}
		}
	}

	// Record the frame for the diagnostics
	{
		Th15DiagFrame& frame = th15_diag_frames[th15_diag_count % th15_diag_frames_max];
		frame.base = base;
		frame.presents = presents;
		for (unsigned int p = 0; p < th15_diag_presents_max; ++p)
			frame.present_time[p] = p < presents ? present_time[p] : base;
		++th15_diag_count;
	}

	// U dumps the diagnostics
	return result;
}

// The present the game sets up at each present call site: the arguments are pushed and the device
// is called, 14 bytes in all (see th15_install_patches)
static const size_t th15_present_setup_size = 14;

// Jumps over the present the game sets up after its present call site, so the code after it runs
// with the result the hook left in eax
static void th15_skip_present_setup(DWORD address) {
	BYTE patch[th15_present_setup_size];
	patch[0] = 0xE9;
	*(DWORD*)(patch + 1) = (address + th15_present_setup_size) - (address + 5);
	for (size_t i = 5; i < th15_present_setup_size; ++i)
		patch[i] = 0x90;
	patch_bytes(address, patch, sizeof(patch));
}

// ---------------------------------------------------------------------------
// Bullet pixel snapping
//
// th15 rounds a sprite's four quad vertices to whole pixels when bit 0 of its flags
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
static bool th15_vm_is_bullet(void* vm) {
	unsigned char* manager = (unsigned char*)*th15_bullet_manager;
	return pixel_snapping_vm_in_pool(vm, manager, 0x98, 0x1494, 2001);
}

static __declspec(naked) void th15_draw_hook() {
	__asm {
		push eax
		push ecx
		push edx
		mov eax, dword ptr [esp + 16]
		push eax
		call th15_vm_is_bullet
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
		push 0047DBA6h
		ret
	}
}

static void th15_install_bullet_pixel_snapping() {
	static const unsigned int draw = 0x0047DBA0;
	static const BYTE draw_expected[] = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x14 };
	th15_pixel_snapping_patched = -1;
	if (memcmp((const void*)draw, draw_expected, sizeof(draw_expected)) != 0) {
		printf("th15 sprite draw entry at 0x%08X doesn't look like the known one, skipping!\n", draw);
		return;
	}
	patch_jmp(draw, th15_draw_hook);
	BYTE nop = 0x90;
	patch_bytes(draw + 5, &nop, 1);
	th15_pixel_snapping_patched = 1;
	printf("th15 bullets keep their fractional position; other sprites keep the game's rounding\n");
}

static bool th15_patch_known_call(DWORD call_site, DWORD expected_target, void* replacement) {
	const BYTE* call = (const BYTE*)call_site;
	if (call[0] != 0xE8 ||
		call_site + 5 + *(const int*)(call + 1) != expected_target) {
		return false;
	}
	patch_call(call_site, replacement);
	return true;
}

static void th15_install_render_reuse_hooks() {
	unsigned int patched = 0;
	static const BYTE task_call_expected[] = { 0x8B, 0x47, 0x08, 0xFF, 0xD0 };
	if (memcmp((const void*)0x0040168D, task_call_expected, sizeof(task_call_expected)) == 0) {
		patch_call(0x0040168D, (void*)th15_task_call_hook);
		++patched;
	} else {
		printf("th15 draw task call at 0x40168D doesn't look like the known one, skipping!\n");
	}

	if (th15_patch_known_call(0x00487B9C, 0x004817D0, (void*)th15_anm_vm_bridge))
		++patched;
	else
		printf("th15 ordinary ANM call at 0x487B9C doesn't look like the known one, skipping!\n");
	if (th15_patch_known_call(0x0041A2E5, 0x004817D0, (void*)th15_enemy_vm_630_bridge))
		++patched;
	else
		printf("th15 enemy ANM call at 0x41A2E5 doesn't look like the known one, skipping!\n");
	if (th15_patch_known_call(0x0041A39B, 0x004817D0, (void*)th15_enemy_vm_28_bridge))
		++patched;
	else
		printf("th15 enemy ANM call at 0x41A39B doesn't look like the known one, skipping!\n");

	static const DWORD composition_sites[] = {
		0x0044EB35, 0x0044ECE5, 0x0044EE40, 0x0044EF77,
	};
	for (DWORD address : composition_sites) {
		if (th15_patch_known_call(address, 0x004817D0,
			(void*)th15_composition_vm_bridge)) {
			++patched;
		} else {
			printf("th15 composition call at 0x%x doesn't look like the known one, skipping!\n",
				address);
		}
	}

	static const BYTE laser_draw_expected[] = { 0x8B, 0x01, 0xFF, 0x50, 0x14 };
	if (memcmp((const void*)0x004419AF, laser_draw_expected, sizeof(laser_draw_expected)) == 0) {
		patch_jmp(0x004419AF, (void*)th15_laser_draw_hook);
		++patched;
	} else {
		printf("th15 straight laser draw at 0x4419AF doesn't look like the known one, skipping!\n");
	}

	static const BYTE up_draw_91[] = { 0xFF, 0x91, 0x4C, 0x01, 0x00, 0x00 };
	static const BYTE up_draw_92[] = { 0xFF, 0x92, 0x4C, 0x01, 0x00, 0x00 };
	static const BYTE vertex_buffer_draw_92[] = { 0xFF, 0x92, 0x44, 0x01, 0x00, 0x00 };
	struct AnmPrimitiveSite {
		DWORD address;
		const BYTE (&expected)[6];
		void* hook;
	};
	// Keep both immediate and vertex-buffer draw sites. The health ring, item
	// collection line and boss effects need both paths covered on extra frames.
	static const AnmPrimitiveSite anm_primitive_sites[] = {
		{ 0x0047E499, up_draw_91, (void*)th15_draw_primitive_up_hook },
		{ 0x00481312, up_draw_92, (void*)th15_draw_primitive_up_hook },
		{ 0x004821E7, up_draw_91, (void*)th15_draw_primitive_up_hook },
		{ 0x004824EC, up_draw_91, (void*)th15_draw_primitive_up_hook },
		{ 0x0048282B, up_draw_91, (void*)th15_draw_primitive_up_hook },
		{ 0x00480FBE, up_draw_92, (void*)th15_draw_primitive_up_hook },
		{ 0x004817BA, up_draw_92, (void*)th15_draw_primitive_up_hook },
		{ 0x00482A5D, up_draw_92, (void*)th15_draw_primitive_up_hook },
		{ 0x00480AAA, vertex_buffer_draw_92, (void*)th15_draw_primitive_hook },
	};
	const unsigned int expected_hooks = 5u + _countof(composition_sites) +
		_countof(anm_primitive_sites);
	for (const AnmPrimitiveSite& site : anm_primitive_sites) {
		if (memcmp((const void*)site.address, site.expected,
			sizeof(site.expected)) == 0) {
			patch_call(site.address, site.hook);
			BYTE nop = 0x90;
			patch_bytes(site.address + sizeof(site.expected) - 1, &nop, 1);
			++patched;
		} else {
			printf("th15 sprite queue draw at 0x%x doesn't look like the known one, skipping!\n",
				site.address);
		}
	}

	// A missing site can leave holes in a seemingly valid layer. Only enable
	// capture when all required sites matched. The original draw can still run.
	th15_hooks_ready = patched == expected_hooks;
	printf("Frame interpolation: %u of %u render-cache hook(s) installed\n",
		patched, expected_hooks);
}

void th15_install_patches() {
	D3D9Hook::SetDeviceResetCallback(th15_release_render_resources);
	{
		static const BYTE expected[] = {
			0xC7, 0x05, 0xCC, 0x7E, 0x4E, 0x00, 0x0C, 0x00, 0x00, 0x00,
		};
		if (!replay_practice_patch_late_stage_exit(&th15_replay_practice_guard,
			0x00450FA0,
			0x0043DCEC, (int*)0x004E7ECC, 12, 0x0043DCF6, 0x0043DD12,
			expected, sizeof(expected))) {
			printf("th15 replay end state at 0x43DCEC doesn't look like the known one, skipping!\n");
		}
		if (!replay_practice_patch_finish_call(0x0045C20B, 0x00450FA0)) {
			printf("th15 replay input end call at 0x45C20B doesn't look like the known one, skipping!\n");
		}
	}
	{
		// Skip the original frame limiter
		BYTE patch[] = { 0xEB, 0x4A };
		patch_bytes(0x004727DE, patch, sizeof(patch));
	}
	{
		// Force fast input latency mode
		BYTE patch[] = { 0xEB };
		patch_bytes(0x00471A86, patch, sizeof(patch)); // Skip over automatic
		patch_bytes(0x00471A9B, patch, sizeof(patch)); // Skip over normal
	}
	{
		// Hook window update
		patch_call(0x00471AB7, th15_window_update_hook);
	}
	if (Config::D3D9Ex) {
		// Redirect Direct3DCreate9 call
		// IAT is being hooked, but thcrap also hooks Direct3DCreate9 in the same place
		// This should force our Direct3DCreate9 hook to be loaded no matter what
		patch_call(0x0047158C, Direct3DCreate9_hook);

		// Extra NOP is needed because we're replacing a FF 15 call, which is 6 bytes long
		BYTE patch[] = { 0x90 };
		patch_bytes(0x00471591, patch, sizeof(patch));
	}
	if (Config::ReplaySpeedControl) {
		// Skip the original replay speed control stuff
		BYTE patch[] = { 0xEB, 0x1D };
		patch_bytes(0x0045CED2, patch, sizeof(patch));
	}
	// The hooks stay installed with interpolation off, so the in-game switch can enable it without
	// a restart. The present hook checks Limiter::PresentRate() before adding extra presentations.
	{
		// Take over the default object render so one presentation can be captured for reuse.
		static const DWORD render_calls[] = { 0x004724CD, 0x004728DD, 0x00472A7C };
		unsigned int render_patched = 0;
		for (DWORD address : render_calls) {
			BYTE* render_call = (BYTE*)address;
			if (render_call[0] == 0xE8) {
				patch_call(address, (void*)th15_render_hook);
				++render_patched;
			} else {
				printf("th15 render call at 0x%x doesn't look like a known one, skipping!\n", address);
			}
		}

		th15_install_render_reuse_hooks();

		// Take over the presents in the three frame functions. The instruction that loads the
		// device for the present is 5 bytes, which is exactly what the hook's call needs, and the
		// 14 bytes after it (the arguments and the present call itself) are skipped over - the hook
		// presents with the same device and arguments the game would have used.
		static const DWORD present_sites[] = { 0x004726EA, 0x00472946, 0x00472B5C };
		unsigned int present_patched = 0;
		for (DWORD address : present_sites) {
			BYTE* present_site = (BYTE*)address;
			if (present_site[0] == 0xA1 && *(DWORD*)(present_site + 1) == 0x004E77D8) {
				patch_call(address, (void*)th15_present_hook);
				th15_skip_present_setup(address + 5);
				++present_patched;
			} else {
				printf("th15 present call at 0x%x doesn't look like a known one, skipping!\n", address);
			}
		}
		printf("Frame interpolation: %u render call(s) and %u present call(s) taken over (setting %d)\n",
			render_patched, present_patched,
			Config::InterpolationFPS ? (int)Config::InterpolationFPS : Config::Interpolation);

		// The overlay shows the frame rate the frames are actually presented at, which only says
		// something (and is only higher than the game's own rate) with the interpolation on - so
		// it is only shown when that and the overlay are both on
		// (the overlay readouts are Config::ShowOverlay's business; see Limiter::Initialize)
		// ...and it goes right after the line the patch itself draws in the bottom left corner,
		// rather than at the bottom right corner of the window where it would sit on top of the
		// frame rate and slowdown readout thprac draws there (see overlay.h)
		overlay_set_present_rate_follow_text(true);
	}
	if (Config::FixBulletPixelSnapping)
		th15_install_bullet_pixel_snapping();
}

FPSTarget th15_replay_callback() {
	if (*CReplayManager::InstancePtr && (*CReplayManager::InstancePtr)->mode == 1) {
		if (th15_paused())
			return FPSTarget::Game;
		// TODO: Reverse engineer this struct instead of being lazy
		auto input = *(DWORD*)0x004E6D10;
		if (input & InputState::Focus)
			return FPSTarget::ReplaySlow;
		else if (input & (InputState::Skip | InputState::Shoot))
			return FPSTarget::ReplaySkip;
	}
	return FPSTarget::Game;
}
