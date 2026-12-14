#pragma once

#include "frame_interpolation_method_A/full_redraw.h"

#include <Windows.h>
#include <vector>

static const size_t th15_bullet_position = 0xC38; // in a bullet: its position, 3 floats
static const size_t th15_bullet_state = 0xC8A;    // in a bullet: what it's doing, 16 bits
static const size_t th15_bullet_flags = 0x20;     // in a bullet: 0x200 holds it (and hides it)
static const size_t th15_object_position = 0x5EC;      // in an animation object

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

// The two renderers share a single motion history and a single set of undo records.
void th15_player_measure(std::vector<void*>* dynamic_vms = nullptr);
bool th15_bullets_held();
bool th15_paused();
float th15_bullet_step_factor(unsigned short state, unsigned int flags);
struct Th15LaserLayout;
const Th15LaserLayout* th15_laser_layout(const void* laser);
void th15_project(float t);
void th15_restore_positions();

namespace Th15FullRedraw {
	void Install();
}
namespace Th15LayerCache {
	bool Ready();
	void Finish();
	void Install();
	void Render();
	bool Present(float t);
}
