// Touhou 15: Legacy of Lunatic Kingdom v1.00b

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "patch_util.h"
#include "limiter.h"
#include "d3d9_hook.h"
#include "extra_state.h"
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
// Frame interpolation, stage 0: extra presentations
// ---------------------------------------------------------------------------
//
// th15 draws a game frame once per frame, with a block that sits in the frame function of the
// scene that's running:
//
//     0x4724A6  CALL [device+0xA4]        BeginScene
//     0x4724B4  FUN_0047E3A0              reset the sprite queue
//     0x4724B9  FUN_0044D630(0x4E77D0)    prepare the render context
//     0x4724CD  FUN_00401620              render every object (they fill the sprite queue)
//     0x4724D8  FUN_0047E3F0([0x503C18])  draw the sprite queue
//     0x4724E9  CALL [device+0x104]       SetTexture(0, NULL)
//     0x4724F7  CALL [device+0xA8]        EndScene
//
// and presents later in the same frame:
//
//     0x4726EA  ...                       Present (through [device+0x44])
//
// Both blocks appear three times, once for the game scene and once for each of the two menu
// scenes: the renders are at 0x4724CD, 0x4728DD and 0x472A7C, the presents at 0x4726EA, 0x472946
// and 0x472B5C, and each present is laid out identically (the device is loaded into eax, the
// arguments are pushed, then the present is called).
//
// zun's engine separates the game's logic from its rendering, so the same state can be drawn again
// by running the render block again - that's what the extra presentations are. The game's own
// present is the first one, and the extra ones are spread evenly over the rest of the frame, right
// where the game would otherwise sit and wait for the next one, so the presents land on the
// display's refresh evenly:
//
//     |-----------------------|-----------------------|-----------------------|
//     present                 present                 present                 present
//     (the game's own)        (extra)                 (extra)                 (the next frame's)
//
// The projection of the drawn objects - moving them forward in time before the extra presentations
// - comes with stage 1. With stage 0 the extra presentations draw the state the game is already in,
// which is the "moved forward by zero frames" case, and is what the infrastructure - the pacing,
// the re-rendering, the overlays of the user's tools, the diagnostics - is validated with.

// ---------------------------------------------------------------------------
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
		th15_track((float*)((char*)object + th15_object_position),
			slot + th15_player_shot_position, false, th15_kind_shot);
		++th15_shots_live;
	}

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

// Where the user's tool builds its frame and where it draws it. thprac's th15 module starts its
// frame (its NewFrame, its UI code, and its EndFrame) from a hook on the return of the scene
// update at 0x4015FA, and draws the overlay it built from a hook on the return of the object
// render at 0x40170A. The extra presentations render the scene again, which erases the overlay the
// game's own pass drew, so the tool has to draw it again for every one of them (see tool_state.h -
// its frame state is found at runtime and set again there, which draws the overlay without running
// any of the tool's own code).
static unsigned char* const th15_tool_frame_address = (unsigned char*)0x004015FA;
static unsigned char* const th15_tool_draw_address = (unsigned char*)0x0040170A;

// The viewport the scene is drawn with, taken from the frame the game's own render ran in: the
// extra presentations have to draw with the same one, and it can differ from what's left over in
// the device (the pause screens, for example, render into a smaller part of the back buffer)
static D3DVIEWPORT9 th15_scene_viewport = {};

// The two transforms the game sets before its render block (its camera setup calls SetTransform with
// D3DTS_VIEW and D3DTS_PROJECTION, from matrices it keeps in a camera object of its own), taken from
// the frame the game's own render ran in. An extra presentation runs after the whole frame has been
// drawn and a menu sets up a camera of its own, so these are put back before the frame is drawn again
// (see th15_extra_presentation).
static D3DMATRIX th15_scene_view = {};
static D3DMATRIX th15_scene_projection = {};
static bool th15_scene_transforms = false;

// The menus draw their text through a list of records the game keeps in the text object it holds at
// [0x4E9A58]: the game's own printf-for-text call appends a record (0x138 bytes each, at +0xC20 -
// FUN_0040C410 does that) and bumps the frame's count of them (+0x19220), and the drawing then walks
// the records that count covers. The list is started over once per frame - that is part of what the
// update walk does, which an extra presentation does not run - so an extra frame that draws the same
// screen while the list still holds the records the game's own frame appended draws that text a
// second time on top of itself, which the alpha blending these screens use turns into text that looks
// a little denser than the game's own frame shows.
//
// So the count the game's own run of the walk started from is kept here and put back before every
// extra presentation: each one then appends its own records from the start of the list, exactly the
// way the game's own frame did.
static const size_t th15_text_record_count = 0x19220;
static const size_t th15_text_record_array = 0xC20;
static unsigned int th15_text_records;

static unsigned int th15_text_count() {
	void* text = *(void**)0x004E9A58;
	return text != nullptr ? *(unsigned int*)((char*)text + th15_text_record_count) : 0;
}

static void th15_text_records_save() {
	th15_text_records = th15_text_count();
}

static void th15_text_records_restore() {
	void* text = *(void**)0x004E9A58;
	if (text != nullptr)
		*(unsigned int*)((char*)text + th15_text_record_count) = th15_text_records;
}

// Remembers the viewport the scene is about to be drawn with, then lets the game's own render run
// exactly as it always did (see th15_extra_presentation for what it's for)
//
// The screen shake: the game keeps the offset it shakes the picture by in the Float2 at 0x4E7E90 and
// zeroes it inside its own draw pass, once it has been applied (the diagnostics showed it going from
// the shake offset to 0 while the frame was drawn, and the picture an extra pass drew came out that
// many pixels away from the one the game's own pass drew - the same pattern as th08's and th20's
// shake). The value the game's pass started with is therefore put back around every extra pass.
static ExtraFloatState th15_shake = { (float*)0x004E7E90, 2 };

// ---------------------------------------------------------------------------
// Frame interpolation: the stage object's transition state
// ---------------------------------------------------------------------------
//
// The stage object at [0x4E9A60] (and the second slot at [0x4E9A5C], 0x6788 bytes) is drawn by
// the callback at 0x40E800, which changes the object in two places:
//
//   0x40EF24: if ([stage+0x6764] > 0) it subtracts one from the stage clear timer at
//             [stage+0x6760]
//   0x40EA0B: if ([stage+0x675C] & 4 and [stage+0x6764] < 30) it allocates the 0x40 byte fade
//             object at 0x40EA1A and registers its tasks
//
// The game draws once a frame, so those callbacks run once a frame. An extra presentation runs the
// render chain again, which subtracts the timer two or three times per game frame and can create
// more than one fade for the same frame. The fade object itself is fine: its own timer runs on the
// update chain, once a frame.
//
// As in th13/th14 the fade is built inline, so the allocation call at 0x40EA1A is guarded:
// returning nullptr there makes the callback take its own failure path (0x40EB02) and skip the
// fade, while the rest of the draw runs normally. The first range is the fade colour and terminal
// flag at +0x339C. The second is the render counters, stage flags and stage timer scalars at
// +0x6750, stopping before the timer's static speed pointer at +0x676C. The last range holds the
// two stage shake values.
static const ExtraByteRange th15_stage_ranges[] = {
	{ 0x339C, 0x08 },
	{ 0x6750, 0x1C },
	{ 0x02E8, 0x08 },
};
static const size_t th15_stage_range_count =
	sizeof(th15_stage_ranges) / sizeof(th15_stage_ranges[0]);
static ExtraRangeState th15_stage_states[2] = {
	{ (void**)0x004E9A5C, th15_stage_ranges, th15_stage_range_count, 0x6788 },
	{ (void**)0x004E9A60, th15_stage_ranges, th15_stage_range_count, 0x6788 },
};
static bool th15_in_extra;

static void th15_stage_save() {
	for (int i = 0; i < 2; ++i)
		extra_range_state_save(&th15_stage_states[i]);
}

static void th15_stage_restore() {
	for (int i = 0; i < 2; ++i)
		extra_range_state_restore(&th15_stage_states[i]);
}

static void* (__cdecl* th15_operator_new)(size_t size) = (void*(__cdecl*)(size_t))0x0049039F;

static void* __cdecl th15_fade_alloc_guard(size_t size) {
	if (th15_in_extra)
		return nullptr;
	return th15_operator_new(size);
}

static void th15_render_hook() {
	IDirect3DDevice9* device = d3d9_hooked_device();
	if (device != nullptr) {
		device->GetViewport(&th15_scene_viewport);
		th15_scene_transforms = SUCCEEDED(device->GetTransform(D3DTS_VIEW, &th15_scene_view)) &&
			SUCCEEDED(device->GetTransform(D3DTS_PROJECTION, &th15_scene_projection));
	}

	// The tool's frame is built by now (it runs from the scene update's return, before this) but
	// not drawn yet (that happens on the return of the render below): the point to watch it from
	ToolState::WatchFrameReady(th15_tool_frame_address, th15_tool_draw_address);

	// What the game's own run of the walk finds the text list at, for the extra presentations to put
	// back (see th15_text_record_count)
	th15_text_records_save();
	extra_float_state_save(&th15_shake);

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

// The camera setup (0x44DEF0) takes its object - the one the game keeps at 0x4E7C68 - on the stack
// and cleans that up itself (ret 4), so it is called like a plain __stdcall function.
static void* const th15_camera_object = (void*)0x004E7C68;
static auto th15_camera_setup_fn = (void(__stdcall*)(void*))0x0044DEF0;

// One extra presentation of the frame: the same render block the game runs, once more, so the state
// the game is in is drawn and presented again, with the bullets projected t frames ahead of it -
// t = 0 is the state the game's own presentation showed, and the presentations of one frame reach
// t = 1, which is where the game's next one takes over. The tool's frame is readied again, so the
// object render below draws its overlay into this presentation the same way it does in the game's
// own one - and it reads the projected positions, so a tool that draws something on the bullets
// (thprac's hitbox display, for example) stays on them.
static void th15_extra_presentation(float t) {
	IDirect3DDevice9* device = d3d9_hooked_device();
	if (device == nullptr)
		return;

	device->BeginScene();
	// The game's own pass set the transforms before this point, and the menus change them, so put back
	// whatever the scene was drawn with (see th15_render_hook)
	if (th15_scene_transforms) {
		device->SetTransform(D3DTS_VIEW, &th15_scene_view);
		device->SetTransform(D3DTS_PROJECTION, &th15_scene_projection);
	}
	// The game's own pass set the viewport before this point, and the pause screens and the menus
	// change it, so put back whatever the scene was drawn with (see th15_render_hook)
	if (th15_scene_viewport.Width != 0)
		device->SetViewport(&th15_scene_viewport);
	// The game sets its camera up before its render block and a menu sets those up differently for
	// itself, so an extra presentation calls the game's own setup again to get the transforms above
	// plus the two values it leaves in the sprite manager that place the queue on screen.
	//
	// The queue is emptied first: the setup draws the queue once on its way in, and with nothing
	// queued that draw does nothing. The render block below empties it again anyway.
	th15_reset_sprite_queue();
	th15_camera_setup_fn(th15_camera_object);
	th15_reset_sprite_queue();
	*(DWORD*)0x004E81E4 = 0xFF;
	th15_prepare_render((void*)0x004E77D0);
	ToolState::ReadyToDraw();
	// The objects are drawn where they will be t frames from now; the render bakes the positions
	// into the sprite queue, so they can go back right after it
	if (Config::InterpolateBulletsAndLasers) {
		th15_bullets_advance(t);
	}
	th15_player_advance(t);
	if (Config::InterpolateBulletsAndLasers) {
		th15_lasers_advance(t);
	}
	InterpolationDiag::Report(
		Config::InterpolatePlayerBody && th15_tracked_count != 0 ? 1u : 0u,
		Config::InterpolatePlayerBody ? th15_options_live : 0u,
		Config::InterpolatePlayerShots ? th15_shots_live : 0u,
		Config::InterpolateBulletsAndLasers ? th15_bullets_moved : 0u,
		Config::InterpolateBulletsAndLasers ? th15_lasers_projected : 0u);
	// The text list goes back to how the game's own run of the walk found it, so this presentation
	// draws the same text that one drew (see th15_text_record_count above)
	th15_text_records_restore();
	// The stage's draw callback advances its transition (see th15_stage_save); put the object back
	// afterwards so an extra pass cannot move the transition a second or third time
	th15_stage_save();
	th15_in_extra = true;
	// Put the shake back for this pass (see the comment above)
	extra_float_state_begin(&th15_shake);
	th15_render_objects();
	extra_float_state_end(&th15_shake);
	th15_in_extra = false;
	th15_stage_restore();
	th15_lasers_undo();
	th15_player_undo();
	th15_bullets_undo();
	th15_draw_sprite_queue(*(void**)0x00503C18);
	device->SetTexture(0, nullptr);
	device->EndScene();

	// The extras are presented with the device's own Present, without the hooks the tools put in
	// front of it (see d3d9_present_bypassing_hooks)
	d3d9_present_bypassing_hooks();
	overlay_mark_presentation();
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

	// The game's own update has run and it is about to put that frame on screen: this is the one
	// point per frame where the movement of the player, its options and its shots can be measured
	th15_player_measure();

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
			// on. An extra presentation costs about as much as the game's own pass did, so if
			// the last ones wouldn't fit before the next frame starts they're dropped (the
			// frame is then presented fewer times, but never late).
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

				if (presents < th15_diag_presents_max)
					QueryPerformanceCounter(&present_time[presents]);
				++presents;

				// Where this presentation sits between the game's own one and the next one:
				// the frames of one game frame are spread evenly over it, so the k-th of
				// extras + 1 of them draws the state k/(extras + 1) frames along (stage 1)
				th15_extra_presentation((float)k / (float)(extras + 1));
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

void th15_install_patches() {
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
		// Take over the object render, only to remember the viewport the scene is drawn with (see
		// th15_render_hook); the render itself runs exactly the way it always did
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

		// The stage's draw callback allocates the stage clear fade at 0x40EA1A; an extra
		// presentation must skip that (see th15_fade_alloc_guard)
		BYTE* fade_call = (BYTE*)0x0040EA1A;
		if (fade_call[0] == 0xE8 &&
			(DWORD)0x0040EA1F + *(DWORD*)(fade_call + 1) == 0x0049039F) {
			patch_call(0x0040EA1A, (void*)th15_fade_alloc_guard);
		} else {
			printf("th15 fade allocation at 0x40EA1A doesn't look like the known one, skipping!\n");
		}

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
