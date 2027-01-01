#include <stdio.h>
#include <string.h>
#include <Windows.h>
#include "config.h"
#include "games.h"
#include "d3d9_hook.h"
#include "overlay.h"
#include "tool_state.h"
#include "extra_state.h"
#include "game_specific.h"
#include "frame_interpolation/interpolation_manager.h"
#include "games/touhou128_render.h"
#include "games/touhou165_render.h"
#include "games/touhou10_render.h"
#include "games/touhou11_render.h"
#include "games/touhou12_render.h"
#include "games/touhou13_render.h"
#include "games/touhou14_render.h"
#include "games/touhou15_render.h"
#include "games/touhou16_render.h"
#include "games/touhou17_render.h"
#include "games/touhou18_render.h"
#include "games/touhou185_render.h"
#include "games/touhou19_render.h"
#include "games/touhou20_render.h"

// th10
static void* const th10_prepare_render_address = (void*)0x00420CD0;

static void* const th10_draw_sprite_queue_address = (void*)0x00442F50;

static void __declspec(naked) th10_prepare_render() {
	__asm {
		push edi
		mov edi, 0x00491C28
		call dword ptr [th10_prepare_render_address]
		pop edi
		ret
	}
}

static void __declspec(naked) th10_draw_sprite_queue() {
	__asm {
		push esi
		mov esi, dword ptr ds:[0x00491C10]
		call dword ptr [th10_draw_sprite_queue_address]
		pop esi
		ret
	}
}

// The call the render block makes into the game: the render walk, which runs every drawing task and
// so fills the sprite queue. It takes the scene object ([0x491BE4]) on the stack and cleans it up
// itself (its `ret 4` is at 0x449E2E).
static auto th10_render_objects = (int(__stdcall*)(void*))0x00449D40;

static void** const th10_scene = (void**)0x00491BE4;

// Where the user's tool builds its frame and where it draws it. thprac's th10 module starts its
// frame from a hook on the return of the update walk at 0x449D0E and draws the overlay it built
// from a hook on the return of the render walk at 0x449E2E; both are the `ret 4` of the walk the
// frame function calls (FUN_00449C00 and FUN_00449D40), which is why the tool state is told about
// them: 0xC2 is what those two bytes hold while no tool is loaded, and the code there takes the
// scene off the stack when it returns (see tool_state.h).
static unsigned char* const th10_tool_frame_address = (unsigned char*)0x00449D0E;

static unsigned char* const th10_tool_draw_address = (unsigned char*)0x00449E2E;

static const unsigned char th10_tool_plain_byte = 0xC2;

static void* const th10_render_context = (void*)0x00491FAC;  // the current 2D context

static const size_t th10_sprite_screen_offset = 0x5C;        // in the sprite manager

// ---------------------------------------------------------------------------
// Frame interpolation: the stage object's transition state
// ---------------------------------------------------------------------------
//
// The stage's transition is not driven only by its update callback. Two of the three tasks it
// registers live on the render chain: FUN_00402230 registers FUN_00403060 -> FUN_00402850 at key
// 7 and FUN_00403070 -> FUN_00402CA0 at key 10, and both change its state:
//
//   0x402F88 (FUN_00402CA0): if ([stage+0x2A20] > 0) FUN_0044BF40(-1.0f), which subtracts one
//                            from the stage clear timer at [stage+0x2A1C..0x2A2C]
//   0x402A61 (FUN_00402850): if ([stage+0x2A18] & 4 and [stage+0x2A20] < 30)
//                            FUN_0043C8B0(3, 30, 0, 0, 0), which creates a 30 frame fade to black
//
// The game runs that chain once per frame. An extra presentation runs it again, so with three
// presentations per game frame the stage clear timer is decremented three times (the transition
// runs three times as fast) and the fade factory can add more than one fade task for one game
// frame. The fade object itself is fine: its own timer runs on the update chain, once a frame.
//
// So an extra pass puts the fields those callbacks change back after its render walk, and the fade
// factory call in FUN_00402850 is skipped while an extra is drawing. The first range is the fade
// counter, colour and terminal flag at +0x1EE4. The second is the three render counters, the stage
// flags and the three scalar fields of the stage timer at +0x2A0C. It stops before the timer's
// static speed pointer at +0x2A28. The last range holds the two stage shake values.
static const ExtraByteRange th10_stage_ranges[] = {
	{ 0x1EE4, 0x0C },
	{ 0x2A0C, 0x1C },
	{ 0x2B34, 0x08 },
};

static const size_t th10_stage_range_count =
	sizeof(th10_stage_ranges) / sizeof(th10_stage_ranges[0]);

static ExtraRangeState th10_stage_states[2] = {
	{ (void**)0x004776E4, th10_stage_ranges, th10_stage_range_count, 0x2B64 },
	{ (void**)0x004776E8, th10_stage_ranges, th10_stage_range_count, 0x2B64 },
};

// Puts the sprite queue back to empty, the way the frame function inlines it (0x43949C)
static void th10_reset_sprite_queue() {
	void* manager = *(void**)th10_sprite_manager;
	if (manager == nullptr)
		return;
	DWORD base = (DWORD)manager + 0x3ADACC;
	*(DWORD*)((char*)manager + 0x3ADAC8) = 0;
	*(DWORD*)((char*)manager + 0x72DACC) = base;
	*(DWORD*)((char*)manager + 0x72DAD0) = base;
}

// The screen shake: GameManager's shake update (0x43C5CA) rolls the game's own random number
// generator, takes it modulo 3 and writes 0, +offset or -offset into the Float2 at 0x491E64 (x) and
// 0x491E68 (y); the drawing paths read it at 0x40288D and 0x402CD9, and the pass clears it at
// 0x4200DC and 0x448747. An extra pass that starts after that clear draws the frame unshaken, so the
// value the game's own pass started with is put back around every extra pass.
static ExtraFloatState th10_shake = { (float*)0x00491E64, 2 };

// th11
static void* const th11_prepare_render_address = (void*)0x0042A300;

static void* const th11_draw_sprite_queue_address = (void*)0x0044FD10;

static void __declspec(naked) th11_prepare_render() {
	__asm {
		push edi
		mov edi, 0x004C3280
		call dword ptr [th11_prepare_render_address]
		pop edi
		ret
	}
}

static void __declspec(naked) th11_draw_sprite_queue() {
	__asm {
		push esi
		mov esi, dword ptr ds:[0x004C3268]
		call dword ptr [th11_draw_sprite_queue_address]
		pop esi
		ret
	}
}

// The plain calls the render block makes into the game
static auto th11_reset_sprite_queue = (void(*)())0x0044FCE0;

static auto th11_render_objects = (int(*)())0x00456E10;

// Where the user's tool builds its frame and where it draws it. thprac's th11 module starts its
// frame from a hook on the return of the scene update at 0x456DEB and draws the overlay it built
// from a hook on the return of the object render at 0x456F12 (see tool_state.h); both are the ret
// of the walk the render block above calls into.
static unsigned char* const th11_tool_frame_address = (unsigned char*)0x00456DEB;

static unsigned char* const th11_tool_draw_address = (unsigned char*)0x00456F12;

static void* const th11_render_context = (void*)0x004C37CC;  // the current 2D context

static void* const th11_sprite_manager = (void*)0x004C3268;

static const size_t th11_sprite_screen_offset = 0xB0;        // in the sprite manager

// The menus draw their text through a list of records the game keeps in the text object it holds at
// [0x4A8D58]: the game's own printf-for-text call appends a record (0x130 bytes each, at +0x87C -
// FUN_004014E0 does that, and FUN_004015A0 is the vsprintf wrapper in front of it) and bumps the
// frame's count of them (+0x1847C), and the drawing then walks the records that count covers
// (FUN_00401670, whose loop at 0x401C56 compares its index with that count). The list is worked
// over once per frame - FUN_004014A0, the compaction that drops the records whose timer ran out, is
// part of what the update walk does, which an extra presentation does not run - so an extra frame
// that draws the same screen while the list still holds the records the game's own frame appended
// draws that text a second time on top of itself, which the alpha blending these screens use turns
// into text that looks a little denser than the game's own frame shows.
//
// So the count the game's own run of the walk started from is kept here and put back before every
// extra presentation: each one then appends its own records from the start of the list, exactly the
// way the game's own frame did.
static const size_t th11_text_record_count = 0x1847C;

static void* const th11_text_object = (void*)0x004A8D58;

static ExtraTextState th11_text = { (void**)th11_text_object, th11_text_record_count };

// The screen shake: the game writes the offset it shakes the picture by into the Float2 at 0x4C379C
// (x) and 0x4C37A0 (y) while the stage is drawn (0x4487B4 and 0x455327) and clears it inside the
// same pass - the diagnostics caught 0x4C379C going from -3.0 to 0 and 0x4C37A0 from 2.0 to 0, and
// the drawing paths read them at 0x403173 and 0x4035D4. An extra pass that starts after that clear
// draws the frame unshaken, so the values the game's own pass started with are put back around every
// extra pass (0x4C37A4 is the third float of the same vector).
static ExtraFloatState th11_shake = { (float*)0x004C379C, 3 };

// ---------------------------------------------------------------------------
// Frame interpolation: the stage object's transition state
// ---------------------------------------------------------------------------
//
// As in th10, part of the stage's transition is driven from its draw callbacks. FUN_004026xx
// registers three tasks on the stage object at [0x4A8D60] (and its second slot [0x4A8D5C]): the
// update one (0x403900, key 0xC) through FUN_00456B70, and two draw ones (0x403910 at key 2 and
// 0x403920 at key 5) through FUN_00456C10. The draw ones change the object:
//
//   0x40383D (FUN_004035A0): if ([stage+0x2FF8] > 0) FUN_00459210(&[stage+0x2FF4], -1.0f), which
//                            subtracts one from the stage clear timer
//   0x40335B (FUN_00403130): if ([stage+0x2FF0] & 4 and [stage+0x2FF8] < 30)
//                            FUN_004489E0(3, 30, 0, 0, 0x0A), which creates a 30 frame fade
//
// The game draws once a frame, so those callbacks run once a frame. An extra presentation runs the
// render chain again, which subtracts the timer two or three times per game frame and can create
// more than one fade for the same frame - the same bug th10 had. The fade object itself is fine:
// its own timer runs on the update chain, once a frame.
//
// So an extra pass puts the fields those callbacks change back after its render walk, and the fade
// factory call at 0x40335B is skipped while an extra is drawing. The first range is the fade
// counter, colour and terminal flag at +0x2324. The second is the three render counters, the stage
// flags and the three scalar fields of the stage timer at +0x2FE4. It stops before the timer's
// static speed pointer at +0x3000. The last range holds the two stage shake values.
static const ExtraByteRange th11_stage_ranges[] = {
	{ 0x2324, 0x0C },
	{ 0x2FE4, 0x1C },
	{ 0x3128, 0x08 },
};

static const size_t th11_stage_range_count =
	sizeof(th11_stage_ranges) / sizeof(th11_stage_ranges[0]);

static ExtraRangeState th11_stage_states[2] = {
	{ (void**)0x004A8D5C, th11_stage_ranges, th11_stage_range_count, 0x3158 },
	{ (void**)0x004A8D60, th11_stage_ranges, th11_stage_range_count, 0x3158 },
};

// th12
// The plain calls the render block makes into the game
static auto th12_reset_sprite_queue = (void(*)())0x0045A380;

static auto th12_render_objects = (int(*)())0x00462620;

static void* const th12_prepare_render_address = (void*)0x00430300;

static void* const th12_draw_sprite_queue_address = (void*)0x0045A3C0;

static void __declspec(naked) th12_prepare_render() {
	__asm {
		push edi
		mov edi, 0x004CE8E8
		call dword ptr [th12_prepare_render_address]
		pop edi
		ret
	}
}

static void __declspec(naked) th12_draw_sprite_queue() {
	__asm {
		push esi
		mov esi, dword ptr ds:[0x004CE8CC]
		call dword ptr [th12_draw_sprite_queue_address]
		pop esi
		ret
	}
}

// Where the user's tool builds its frame and where it draws it. thprac's th12 module starts its
// frame from a hook on the return of the scene update at 0x4625FB and draws the overlay it built
// from a hook on the return of the object render at 0x462722 (see tool_state.h); both are the ret
// of the walk the render block above calls into.
static unsigned char* const th12_tool_frame_address = (unsigned char*)0x004625FB;

static unsigned char* const th12_tool_draw_address = (unsigned char*)0x00462722;

// The menus draw their text through a list of records the game keeps in the text object it holds at
// [0x4B43B8]: the game's own printf-for-text call appends a record (0x138 bytes each, at +0x97C -
// FUN_004014F0 does that) and bumps the frame's count of them (+0x18F7C), and the drawing then walks
// the records that count covers (FUN_00401790). The list is started over once per frame - that is
// part of what the update walk does, which an extra presentation does not run - so an extra frame
// that draws the same screen while the list still holds the records the game's own frame appended
// draws that text a second time on top of itself, which the alpha blending these screens use turns
// into text that looks a little denser than the game's own frame shows.
//
// So the count the game's own run of the walk started from is kept here and put back before every
// extra presentation: each one then appends its own records from the start of the list, exactly the
// way the game's own frame did.
static const size_t th12_text_record_count = 0x18F7C;

static ExtraTextState th12_text = { (void**)0x004B43B8, th12_text_record_count };

// The screen shake: the game keeps the offset it shakes the picture by in the Float2 at 0x4CEE04 and
// zeroes it inside its own draw pass, once it has been applied (the diagnostics showed it going from
// (+-1.1,+-1.1) to (0,0) while the frame was drawn, and the picture an extra pass drew came out that
// many pixels away from the one the game's own pass drew - the same pattern as th08's and th20's
// shake). The value the game's pass started with is therefore put back around every extra pass.
static ExtraFloatState th12_shake = { (float*)0x004CEE04, 2 };

// ---------------------------------------------------------------------------
// Frame interpolation: the stage object's transition state
// ---------------------------------------------------------------------------
//
// th12 uses the same layout as th10 and th11. The stage object at [0x4B43C0] (and the second
// slot at [0x4B43BC]) has an update task (0x403EC0 -> 0x403020) and two draw tasks:
// 0x403ED0 -> 0x4036F0 and 0x403EE0 -> 0x403B60. The draw ones change the object:
//
//   0x403E0D (FUN_00403B60): if ([stage+0x35C4] > 0) FUN_00464A20(&[stage+0x35C0], -1.0f), which
//                            subtracts one from the stage clear timer
//   0x40391D (FUN_004036F0): if ([stage+0x35BC] & 4 and [stage+0x35C4] < 30)
//                            FUN_004529A0(3, 30, 0, 0, 0, 0x0B), which creates a 30 frame fade
//
// The game draws once a frame, so those callbacks run once a frame. An extra presentation runs the
// render chain again, which subtracts the timer two or three times per game frame and can create
// more than one fade for the same frame. The fade object itself is fine: its own timer runs on the
// update chain, once a frame.
//
// So an extra pass puts the fields those callbacks change back after its render walk, and the fade
// factory call at 0x40391D is skipped while an extra is drawing. The first range is the fade
// counter, colour and terminal flag at +0x2770. The second is the three render counters, the stage
// flags and the three scalar fields of the stage timer at +0x35B0. It stops before the timer's
// static speed pointer at +0x35CC. The last range holds the two stage shake values.
static const ExtraByteRange th12_stage_ranges[] = {
	{ 0x2770, 0x0C },
	{ 0x35B0, 0x1C },
	{ 0x36F4, 0x08 },
};

static const size_t th12_stage_range_count =
	sizeof(th12_stage_ranges) / sizeof(th12_stage_ranges[0]);

static ExtraRangeState th12_stage_states[2] = {
	{ (void**)0x004B43BC, th12_stage_ranges, th12_stage_range_count, 0x3724 },
	{ (void**)0x004B43C0, th12_stage_ranges, th12_stage_range_count, 0x3724 },
};

// The camera setup (0x430910) takes its object - the one the game keeps at 0x4CEC04 - in EDI, which a
// plain call cannot set, so it goes through this. EDI is callee-saved, so the caller's value is put
// back before returning.
static void* const th12_camera_setup_address = (void*)0x00430910;

static void __declspec(naked) th12_camera_setup() {
	__asm {
		push edi
		mov edi, 0x004CEC04
		call dword ptr [th12_camera_setup_address]
		pop edi
		ret
	}
}

// th13
// The plain calls the render block makes into the game
static auto th13_reset_sprite_queue = (void(*)())0x00467960;

static auto th13_render_objects = (int(*)())0x00470C30;

static void* const th13_prepare_render_address = (void*)0x0043B080;

static void* const th13_draw_sprite_queue_address = (void*)0x004679A0;

// The two helpers that want their object in a register (see the top of this file). Both registers
// are callee-saved, so the value the caller had in them is put back before returning - leaving
// them holding the object would hand the caller something else than what it had (the game's own
// call sites simply never used those registers again, which is why the game gets away with it).
static void __declspec(naked) th13_prepare_render() {
	__asm {
		push edi
		mov edi, 0x004DC6A0
		call dword ptr [th13_prepare_render_address]
		pop edi
		ret
	}
}

static void __declspec(naked) th13_draw_sprite_queue() {
	__asm {
		push esi
		mov esi, dword ptr ds:[0x004DC688]
		call dword ptr [th13_draw_sprite_queue_address]
		pop esi
		ret
	}
}

// Where the user's tool builds its frame and where it draws it. thprac's th13 module starts its
// frame from a hook on the return of the scene update at 0x470C04 and draws the overlay it built
// from a hook on the return of the object render at 0x470D27 (see tool_state.h).
static unsigned char* const th13_tool_frame_address = (unsigned char*)0x00470C04;

static unsigned char* const th13_tool_draw_address = (unsigned char*)0x00470D27;

// The screen shake: the game keeps the offset it shakes the picture by in the Float2 at 0x4DCBE8 and
// zeroes it inside its own draw pass, once it has been applied (the diagnostics showed it going from
// the shake offset to 0 while the frame was drawn, and the picture an extra pass drew came out that
// many pixels away from the one the game's own pass drew - the same pattern as th08's and th20's
// shake). The value the game's pass started with is therefore put back around every extra pass.
static ExtraFloatState th13_shake = { (float*)0x004DCBE8, 2 };

// ---------------------------------------------------------------------------
// Frame interpolation: the stage object's transition state
// ---------------------------------------------------------------------------
//
// The stage object at [0x4C216C] (and the second slot at [0x4C2168], 0x41C0 bytes) has an update
// task (0x407680 -> 0x406680) and two draw tasks (0x407690 -> 0x406D90 and 0x4076A0 -> 0x407310).
// The draw ones change the object:
//
//   0x4075B4 (FUN_00407310): if ([stage+0x4054] > 0) FUN_004732C0(&[stage+0x4050], -1.0f), which
//                            subtracts one from the stage clear timer
//   0x406F99 (FUN_00406D90): if ([stage+0x404C] & 4 and [stage+0x4054] < 30) it allocates the
//                            0x44 byte fade object (0x406FA8 -> operator new) and registers its
//                            tasks with callbacks 0x45EF50/0x45F4C0
//
// The game draws once a frame, so those callbacks run once a frame. An extra presentation runs the
// render chain again, which subtracts the timer two or three times per game frame and can create
// more than one fade for the same frame. The fade object itself is fine: its own timer runs on the
// update chain, once a frame.
//
// Unlike th10-th12 the fade object is built inline instead of through a factory, so the allocation
// call at 0x406FA8 is what is guarded: returning nullptr there makes the callback take its own
// "allocation failed" path (0x407055) and skip the fade, while the rest of the draw runs normally.
// Only the fields the callbacks change are copied. The first range is the fade counter, colour and
// terminal flag at +0x2F34. The second is the render counters, stage flags and stage timer scalars
// at +0x4040, stopping before the timer's static speed pointer at +0x405C. The last range holds the
// two stage shake values.
static const ExtraByteRange th13_stage_ranges[] = {
	{ 0x2F34, 0x08 },
	{ 0x4040, 0x1C },
	{ 0x4190, 0x08 },
};

static const size_t th13_stage_range_count =
	sizeof(th13_stage_ranges) / sizeof(th13_stage_ranges[0]);

static ExtraRangeState th13_stage_states[2] = {
	{ (void**)0x004C2168, th13_stage_ranges, th13_stage_range_count, 0x41C0 },
	{ (void**)0x004C216C, th13_stage_ranges, th13_stage_range_count, 0x41C0 },
};

// The camera setup (0x43B900) takes its object - the one the game keeps at 0x4DC9D0 - in EDI, which a
// plain call cannot set, so it goes through this. EDI is callee-saved, so the caller's value is put
// back before returning.
static void* const th13_camera_setup_address = (void*)0x0043B900;

static void __declspec(naked) th13_camera_setup() {
	__asm {
		push edi
		mov edi, 0x004DC9D0
		call dword ptr [th13_camera_setup_address]
		pop edi
		ret
	}
}

// th14
// The plain calls the render block makes into the game
static auto th14_reset_sprite_queue = (void(*)())0x00475E60;

static auto th14_prepare_render = (void(__fastcall*)(void*))0x00445940; // ECX = the render context

static auto th14_render_objects = (void(*)())0x004013B0;                // renders every object

static auto th14_draw_sprite_queue = (void(__fastcall*)(void*))0x00475EB0; // ECX = the queue's owner

// Where the user's tool builds its frame and where it draws it. thprac's th14 module starts its
// frame (its NewFrame, its UI code, and its EndFrame) from a hook on the return of the scene update
// at 0x40138A, and draws the overlay it built from a hook on the return of the object render at
// 0x40149A. The extra presentations render the scene again, which erases the overlay the game's own
// pass drew, so the tool has to draw it again for every one of them (see tool_state.h - its frame
// state is found at runtime and set again there, which draws the overlay without running any of the
// tool's own code).
static unsigned char* const th14_tool_frame_address = (unsigned char*)0x0040138A;

static unsigned char* const th14_tool_draw_address = (unsigned char*)0x0040149A;

// The menus draw their text through a list of records the game keeps in the text object it holds at
// [0x4DB520]: the game's own printf-for-text call appends a record (0x138 bytes each, at +0xBAC) and
// bumps the frame's count of them (+0x191AC), and the drawing then walks the records that count
// covers. The list is started over once per frame - that is part of what the update walk does, which
// an extra presentation does not run - so an extra frame that draws the same screen while the list
// still holds the records the game's own frame appended draws that text a second time, with whatever
// the drawing left in those records: the replay screens' information line comes out twice, offset
// more and more along it. It only shows from the second extra presentation of a frame on, because
// that is the one that draws into the same back buffer the game's own frame was presented from.
//
// So the count the game's own run of the walk started from is kept here and put back before every
// extra presentation: each one then appends its own records from the start of the list, exactly the
// way the game's own frame did.
static const size_t th14_text_record_count = 0x191AC; // the same field as th13's +0x1915C

static ExtraTextState th14_text = { (void**)0x004DB520, th14_text_record_count };

// The screen shake: the game keeps the offsets it shakes the picture by in two Float2s, at 0x4D93B8
// (the background layers) and 0x4D9610, and zeroes them inside its own draw pass once they have been
// applied (the diagnostics showed both going from their shake values to 0 while the frame was drawn,
// and the picture an extra pass drew came out that many pixels away from the one the game's own pass
// drew - the same pattern as th08's and th20's shake). The values the game's pass started with are
// therefore put back around every extra pass.
static ExtraFloatState th14_shake_back = { (float*)0x004D93B8, 2 };

static ExtraFloatState th14_shake_front = { (float*)0x004D9610, 2 };

// ---------------------------------------------------------------------------
// Frame interpolation: the stage object's transition state
// ---------------------------------------------------------------------------
//
// The stage object at [0x4DB528] (and the second slot at [0x4DB524], 0x43A0 bytes) registers its
// tasks in FUN_0040D3D0: key 0x0D callback 0x40EB70 (update), key 3 callback 0x40EB80 and key 5
// callback 0x40EB90 (both draw). The draw callbacks change the object:
//
//   0x40EA4A (FUN_0040E790): if ([stage+0x422C] > 0) it subtracts one from the stage clear timer
//                            (the helper at 0x408B00 with &[stage+0x4228])
//   0x40E4F6 (FUN_0040E2F0): if ([stage+0x4224] & 4 and [stage+0x422C] < 30) it allocates the 0x44
//                            byte fade object at 0x40E513 and registers its tasks
//
// The game draws once a frame, so those callbacks run once a frame. An extra presentation runs the
// render chain again, which subtracts the timer two or three times per game frame and can create
// more than one fade for the same frame. The fade object itself is fine: its own timer runs on the
// update chain, once a frame.
//
// As in th13 the fade is built inline, so the allocation call at 0x40E513 is what is guarded:
// returning nullptr there makes the callback take its own failure path (0x40E5E7) and skip the
// fade, while the rest of the draw runs normally. The first range is the fade counter, colour and
// terminal flag at +0x3090. The second is the render counters, stage flags and stage timer scalars
// at +0x4218, stopping before the timer's static speed pointer at +0x4234. The last range holds the
// two stage shake values.
static const ExtraByteRange th14_stage_ranges[] = {
	{ 0x3090, 0x0C },
	{ 0x4218, 0x1C },
	{ 0x4370, 0x08 },
};

static const size_t th14_stage_range_count =
	sizeof(th14_stage_ranges) / sizeof(th14_stage_ranges[0]);

static ExtraRangeState th14_stage_states[2] = {
	{ (void**)0x004DB524, th14_stage_ranges, th14_stage_range_count, 0x43A0 },
	{ (void**)0x004DB528, th14_stage_ranges, th14_stage_range_count, 0x43A0 },
};

// The camera setup (0x4461E0) takes its object - the one the game keeps at 0x4D93E8 - on the stack
// and cleans that up itself (ret 4), so it is called like a plain __stdcall function.
static void* const th14_camera_object = (void*)0x004D93E8;

static auto th14_camera_setup_fn = (void(__stdcall*)(void*))0x004461E0;

// th15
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

static ExtraTextState th15_text = { (void**)0x004E9A58, th15_text_record_count };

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

// The camera setup (0x44DEF0) takes its object - the one the game keeps at 0x4E7C68 - on the stack
// and cleans that up itself (ret 4), so it is called like a plain __stdcall function.
static void* const th15_camera_object = (void*)0x004E7C68;
static auto th15_camera_setup_fn = (void(__stdcall*)(void*))0x0044DEF0;

// th16
// The plain calls the render block makes into the game
static auto th16_reset_sprite_queue = (void(*)())0x00465A30;

static auto th16_draw_sprite_queue = (void(__fastcall*)(void*))0x00465A80; // ECX = the sprite manager

static auto th16_prepare_render = (void(__fastcall*)(void*))0x0043C4F0;    // ECX = the render context

static auto th16_render_objects = (void(*)())0x004015A0;                   // renders every object

// The camera setup, called with the camera object; it is __stdcall (it cleans its argument up)
static auto th16_camera_setup = (void(__stdcall*)(void*))0x0043C710;

static void* const th16_camera_object = (void*)0x004C1560;

static void* const th16_render_context = (void*)0x004C10D0;

static void** const th16_sprite_manager = (void**)0x004C0F48;

// The dword the render block sets to 0xFF
static DWORD* const th16_render_flag = (DWORD*)0x004C1ADC;

// Where the user's tool builds its frame and where it draws it. thprac's th16 module starts its
// frame (its NewFrame, its UI code, and its EndFrame) from a hook on the return of the scene
// update at 0x40156F, and draws the overlay it built from a hook on the return of the object
// render at 0x40168A. The extra presentations render the scene again, which erases the overlay the
// game's own pass drew, so the tool has to draw it again for every one of them (see tool_state.h -
// its frame state is found at runtime and set again there, which draws the overlay without running
// any of the tool's own code).
static unsigned char* const th16_tool_frame_address = (unsigned char*)0x0040156F;

static unsigned char* const th16_tool_draw_address = (unsigned char*)0x0040168A;

// The menus draw their text through a list of records the game keeps in the text object it holds
// at [0x4A6D98]: drawing a string appends a record (0x138 bytes each, at +0xBF0 - the append is
// FUN_00408140) and bumps the frame's count of them (+0x19208), and the object's own draw then
// walks the records that count covers. The appends happen while the frame is being drawn, so an
// extra presentation that draws the same screen appends its own records after the ones the game's
// own pass left behind and draws both - the same text twice, which the alpha blending these
// screens use turns into text that looks a little denser than the game's own frame shows, or,
// where the second batch is placed differently, into a second copy of it.
//
// So the count the game's own pass started from is kept here and put back before every extra
// presentation: each one then appends its own records from the start of the list, exactly the way
// the game's own frame did, and what it leaves behind is what the game's own pass left.
static const size_t th16_text_record_count = 0x19208;

static ExtraTextState th16_text = { (void**)0x004A6D98, th16_text_record_count };

// The screen shake: the game keeps the offset it shakes the picture by in the Float2 at 0x4C1788 and
// zeroes it inside its own draw pass, once it has been applied (the diagnostics showed it going from
// the shake offset to 0 while the frame was drawn, and the picture an extra pass drew came out that
// many pixels away from the one the game's own pass drew - the same pattern as th08's and th20's
// shake). The value the game's pass started with is therefore put back around every extra pass.
static ExtraFloatState th16_shake = { (float*)0x004C1788, 2 };

// ---------------------------------------------------------------------------
// Frame interpolation: the stage object's transition state
// ---------------------------------------------------------------------------
//
// The stage object at [0x4A6DA0] (and the second slot at [0x4A6D9C], 0x66F0 bytes) is drawn by
// the callback at 0x409F90, which changes the object in two places:
//
//   0x40A6D0: if ([stage+0x66CC] > 0) it subtracts one from the stage clear timer at
//             [stage+0x66C8]
//   0x40A1AB: if ([stage+0x66C4] & 4 and [stage+0x66CC] < 30) it allocates the 0x40 byte fade
//             object at 0x40A1BA and registers its tasks
//
// The game draws once a frame, so those callbacks run once a frame. An extra presentation runs the
// render chain again, which subtracts the timer two or three times per game frame and can create
// more than one fade for the same frame. The fade object itself is fine: its own timer runs on the
// update chain, once a frame.
//
// Only the transition fields are put back, not the whole object: restoring the object's pointers
// put back handles to objects the draw pass may have replaced, which crashed when the next stage
// loaded.
static const ExtraByteRange th16_stage_ranges[] = {
	{ 0x3350, 0x04 },
	{ 0x66B8, 0x24 },
};

static ExtraRangeState th16_stage_states[] = {
	{ (void**)0x004A6D9C, th16_stage_ranges, _countof(th16_stage_ranges), 0x66F0 },
	{ (void**)0x004A6DA0, th16_stage_ranges, _countof(th16_stage_ranges), 0x66F0 },
};

// th17
// The plain calls the render block makes into the game
static auto th17_reset_sprite_queue = (void(*)())0x0046D050;

static auto th17_draw_sprite_queue = (void(__fastcall*)(void*))0x0046D0A0; // ECX = the sprite manager

static auto th17_prepare_render = (void(__fastcall*)(void*))0x004421C0;    // ECX = the render context

static auto th17_render_objects = (void(*)())0x004013E0;                   // renders every object

static void* const th17_scene_object = (void*)0x004B5AE0;

static void** const th17_sprite_manager = (void**)0x00509A20;

// The dword the render block sets to 0xFF
static DWORD* const th17_render_flag = (DWORD*)0x004B64F0;

// Where the camera the scene is drawn with is kept, and what sits in it
static const size_t th17_camera_pointer = 0x6E8;   // in the scene: the camera view in use

static const size_t th17_camera_view = 0x60;       // in the camera: the view transform

static const size_t th17_camera_projection = 0xA0; // the projection transform

static const size_t th17_camera_queue = 0xFC;      // the two floats the sprite manager gets

static const size_t th17_camera_viewport = 0xE0;   // the viewport

static const size_t th17_sprite_queue = 0xD0;      // in the sprite manager: where the queue goes

// Where the user's tool builds its frame and where it draws it. thprac's th17 module starts its
// frame (its NewFrame, its UI code, and its EndFrame) from a hook on the return of the scene
// update at 0x4013B5, and draws the overlay it built from a hook on the return of the object
// render at 0x4014D0. The extra presentations render the scene again, which erases the overlay the
// game's own pass drew, so the tool has to draw it again for every one of them (see tool_state.h -
// its frame state is found at runtime and set again there, which draws the overlay without running
// any of the tool's own code).
static unsigned char* const th17_tool_frame_address = (unsigned char*)0x004013B5;

static unsigned char* const th17_tool_draw_address = (unsigned char*)0x004014D0;

// The menus draw their text through a list of records the game keeps in the text object it holds
// at [0x4B7678]: drawing a string appends a record (0x138 bytes each, at +0xC10 - the append is
// FUN_00408190) and bumps the frame's count of them (+0x19210), and the object's own draw
// (FUN_00408560) then walks the records that count covers. The appends happen while the frame is
// being drawn, so an extra presentation that draws the same screen appends its own records after
// the ones the game's own pass left behind and draws both - the same text twice, which the alpha
// blending these screens use turns into text that looks a little denser than the game's own frame
// shows, or, where the second batch is placed differently, into a second copy of it.
//
// So the count the game's own pass started from is kept here and put back before every extra
// presentation: each one then appends its own records from the start of the list, exactly the way
// the game's own frame did, and what it leaves behind is what the game's own pass left.
static void** const th17_text_object = (void**)0x004B7678;

static const size_t th17_text_record_count = 0x19210;

static ExtraTextState th17_text = { th17_text_object, th17_text_record_count };

// Sets the camera of the current scene up again the way FUN_00409460 does for the view the frame
// chose (see the comment above). The scene keeps several camera views; the one the frame is drawn
// with is the one [0x4B5AE0+0x6E8] points at, so an extra presentation can set the same state up
// without knowing which index the frame function used.
static void th17_camera_setup() {
	char* camera = *(char**)((char*)th17_scene_object + th17_camera_pointer);
	if (camera == nullptr)
		return;
	IDirect3DDevice9* device = d3d9_hooked_device();
	if (device == nullptr)
		return;

	device->SetTransform(D3DTS_VIEW, (const D3DMATRIX*)(camera + th17_camera_view));
	device->SetTransform(D3DTS_PROJECTION, (const D3DMATRIX*)(camera + th17_camera_projection));

	char* sprites = *(char**)th17_sprite_manager;
	if (sprites != nullptr) {
		*(float*)(sprites + th17_sprite_queue) = *(float*)(camera + th17_camera_queue);
		*(float*)(sprites + th17_sprite_queue + 4) = *(float*)(camera + th17_camera_queue + 4);
	}

	device->SetViewport((const D3DVIEWPORT9*)(camera + th17_camera_viewport));
}

// The screen shake: the game keeps the offset it shakes the picture by in the Float2 at 0x4B6198 and
// zeroes it inside its own draw pass, once it has been applied (the diagnostics showed it going from
// the shake offset to 0 while the frame was drawn, and the picture an extra pass drew came out that
// many pixels away from the one the game's own pass drew - the same pattern as th08's and th20's
// shake). The value the game's pass started with is therefore put back around every extra pass.
static ExtraFloatState th17_shake = { (float*)0x004B6198, 2 };

// ---------------------------------------------------------------------------
// Frame interpolation: the stage object's transition state
// ---------------------------------------------------------------------------
//
// The stage object at [0x4B7680] (and the second slot at [0x4B767C], 0x67B8 bytes) is drawn by
// the callback at 0x40A590, which changes the object in two places:
//
//   0x40AC7C: if ([stage+0x6794] > 0) it subtracts one from the stage clear timer at
//             [stage+0x6790]
//   0x40A76E: if ([stage+0x678C] & 4 and [stage+0x6794] < 30) it allocates the 0x40 byte fade
//             object at 0x40A77D and registers its tasks
//
// The game draws once a frame, so those callbacks run once a frame. An extra presentation runs the
// render chain again, which subtracts the timer two or three times per game frame and can create
// more than one fade for the same frame. The fade object itself is fine: its own timer runs on the
// update chain, once a frame.
//
// The allocation call at 0x40A77D is guarded. Unlike th13-th16, the next instruction dereferences
// the result without checking it, so returning nullptr there crashes at 0x40A789. During an extra
// pass the wrapper instead drops the call's return address and size argument, then jumps to the
// callback's own failure path at 0x40A890.
//
// Only the transition fields are put back, not the whole object: restoring the object's pointers
// puts back handles to objects the draw pass may have replaced, which crashes when the next stage
// loads.
static const ExtraByteRange th17_stage_ranges[] = {
	{ 0x33B4, 0x04 },
	{ 0x6780, 0x24 },
};

static ExtraRangeState th17_stage_states[] = {
	{ (void**)0x004B767C, th17_stage_ranges, _countof(th17_stage_ranges), 0x67B8 },
	{ (void**)0x004B7680, th17_stage_ranges, _countof(th17_stage_ranges), 0x67B8 },
};

// th18
// The plain calls the render block makes into the game
static auto th18_reset_sprite_queue = (void(*)())0x0047E6E0;

static auto th18_draw_sprite_queue = (void(__fastcall*)(void*))0x0047E730; // ECX = the sprite manager

static auto th18_render_objects = (void(*)())0x00401420;                   // renders every object

static void** const th18_sprite_manager = (void**)0x0051F65C;

// The dword the render block sets to 0xFF (and back to 0) around its first draw of the queue
static DWORD* const th18_render_flag = (DWORD*)0x004CD918;

// The two floats the frame function copies into the sprite manager to place the queue on screen
// (the sprite manager gets them at +0xD8/+0xDC)
static const size_t th18_sprite_queue = 0xD8;

// Where the user's tool builds its frame and where it draws it. thprac's th18 module starts its
// frame (its NewFrame, its UI code, and its EndFrame) from a hook on the return of the scene
// update at 0x4013F5, and draws the overlay it built from a hook on the return of the object
// render at 0x401510. The extra presentations render the scene again, which erases the overlay the
// game's own pass drew, so the tool has to draw it again for every one of them (see tool_state.h -
// its frame state is found at runtime and set again there, which draws the overlay without running
// any of the tool's own code).
static unsigned char* const th18_tool_frame_address = (unsigned char*)0x004013F5;

static unsigned char* const th18_tool_draw_address = (unsigned char*)0x00401510;

// The menus draw their text through a list of records the game keeps in the manager it holds at
// [0x4CF2AC] (thprac calls the global the ASCII manager): drawing a string appends a record (0x138
// bytes each, at +0xC24 - the append is 0x419B90, which refuses to go past 0x140 of them) and
// bumps the frame's count of them (+0x19224), and the manager's own draw (0x41A180, the task
// 0x419940 the setup registers with the draw chain) then walks the records that count covers. The
// appends happen while the frame is being drawn, so an extra presentation that draws the same
// screen appends its own records after the ones the game's own pass left behind and draws both -
// the same text twice, which the alpha blending these screens use turns into text that looks a
// little denser than the game's own frame shows, or, where the second batch is placed differently,
// into a second copy of it.
//
// The count is put back to what the game's own pass started from before every extra presentation:
// each one then appends its own records from the start of the list, exactly the way the game's own
// frame did, and what it leaves behind is what the game's own pass left. The count being reset
// every frame is the other half of it: that happens in the update pass, which the extra
// presentations don't replay (the manager's aging task, 0x4198B0, is registered with the update
// chain at 0x4195AA, and it is what compacts the records and writes the surviving count back).
//
// The other values the appends touch (+0x19228, +0x1922B, +0x19244 and so on) are the layout
// style of the next record, set by the caller before each append; an extra presentation runs the
// same drawing code and sets them to the same values again, so the count is all that has to go
// back (the same holds for th12, th14, th15 and th16; th13 needed a handful of them, and if th18's
// text still comes out a little shifted that is where to look next).
static void** const th18_text_object = (void**)0x004CF2AC;

static const size_t th18_text_record_count = 0x19224;

static ExtraTextState th18_text = { th18_text_object, th18_text_record_count };

// Remembers the viewport, the transforms and the two queue floats the scene is about to be drawn
// with, then lets the game's own render run exactly as it always did
// The screen shake: the game keeps the offset it shakes the picture by in the Float2 at 0x4CD574 and
// zeroes it inside its own draw pass, once it has been applied (the diagnostics showed it going from
// the shake offset to 0 while the frame was drawn, and the picture an extra pass drew came out that
// many pixels away from the one the game's own pass drew - the same pattern as th08's and th20's
// shake). The value the game's pass started with is therefore put back around every extra pass.
static ExtraFloatState th18_shake = { (float*)0x004CD574, 2 };

// ---------------------------------------------------------------------------
// Frame interpolation: the stage object's transition state
// ---------------------------------------------------------------------------
//
// The stage object at [0x4CF2B0] (and the second slot at [0x4CF2B4], 0x34A0 bytes) is drawn by
// the callback at 0x41C2A0, which changes the object in two places:
//
//   0x41C995: if ([stage+0x347C] > 0) it subtracts one from the stage clear timer at
//             [stage+0x3478]
//   0x41C481: if ([stage+0x3474] & 4 and [stage+0x347C] < 30) it allocates the 0x40 byte fade
//             object at 0x41C490 and registers its tasks
//
// The game draws once a frame, so those callbacks run once a frame. An extra presentation runs the
// render chain again, which subtracts the timer two or three times per game frame and can create
// more than one fade for the same frame. The fade object itself is fine: its own timer runs on the
// update chain, once a frame.
//
// Only the transition fields are put back, not the whole object: restoring the object's pointers
// put back handles to objects the draw pass may have replaced, which crashed when the next stage
// loaded.
static const ExtraByteRange th18_stage_ranges[] = {
	{ 0x344C, 0x04 },
	{ 0x3468, 0x24 },
};

static ExtraRangeState th18_stage_states[] = {
	{ (void**)0x004CF2B0, th18_stage_ranges, _countof(th18_stage_ranges), 0x34A0 },
	{ (void**)0x004CF2B4, th18_stage_ranges, _countof(th18_stage_ranges), 0x34A0 },
};

// th185
// The two frame functions at 0x475290 and 0x475480 both run the update chain, begin a scene,
// reset and flush the sprite queue around the render chain, end the scene and present. Only the
// pacing around that differs. These are the calls those two functions share.
static auto th185_reset_sprite_queue = (void(*)())0x00480DC0;

static auto th185_draw_sprite_queue = (void(__fastcall*)(void*))0x00480E10;

static auto th185_render_objects = (void(*)())0x00401410;

static void** const th185_sprite_manager = (void**)0x00529E88;

static DWORD* const th185_render_flag = (DWORD*)0x004D5DE8;

static const size_t th185_sprite_queue = 0xD8; // two floats in the sprite manager

// thprac builds and draws its frame at these two return addresses, as it does on th18.
static unsigned char* const th185_tool_frame_address = (unsigned char*)0x004013DD;

static unsigned char* const th185_tool_draw_address = (unsigned char*)0x004014FA;

// The ASCII manager's records start at +0xC24 and its per-frame record count is at +0x19224.
// Drawing a menu string appends a record. Replaying the render walk without putting the count back
// would draw the game's own text and then another copy from the extra pass.
static void** const th185_text_object = (void**)0x004D7AD0;

static const size_t th185_text_record_count = 0x19224;

static ExtraTextState th185_text = { th185_text_object, th185_text_record_count };

// The stage object's two draw callbacks decrement the stage-clear timer and can create the fade
// object. Reproducing the render chain would otherwise do that two or three times per game frame.
// Only the fields those callbacks touch are put back after each extra pass.
static const ExtraByteRange th185_stage_ranges[] = {
	{ 0x032C, 0x08 },
	{ 0x344C, 0x04 },
	{ 0x3468, 0x24 },
};

static ExtraRangeState th185_stage_states[] = {
	{ (void**)0x004D7AD8, th185_stage_ranges, _countof(th185_stage_ranges), 0x34A0 },
	{ (void**)0x004D7AD4, th185_stage_ranges, _countof(th185_stage_ranges), 0x34A0 },
};

// th19
// The plain calls the render block makes into the game
static auto th19_reset_sprite_queue = (void(*)())th19_rebase(0x004CA3C0);

static auto th19_draw_sprite_queue = (void(__fastcall*)(void*))th19_rebase(0x004CA360); // ECX = the sprite manager

static auto th19_render_objects = (void(*)())th19_rebase(0x004D71A0);

// The dword the render block sets to 0xFF (and back to 0) around its first draw of the queue
static DWORD* th19_render_flag = (DWORD*)th19_rebase(0x0062C70C);

// Where the user's tool builds its frame and where it draws it. thprac's th19 module starts its
// frame (its NewFrame, its UI code and its EndFrame) from a hook on the return of the scene update
// at 0x4D715F - the `ret` the update walk 0x4D7000 ends with - and draws the overlay it built from
// a hook on the return of the object render at 0x4D72C0, the `ret` the render walk 0x4D71A0 ends
// with. The extra presentations draw the scene again, which erases the overlay the game's own pass
// drew, so the tool has to draw it again for every one of them (see tool_state.h).
static unsigned char* th19_tool_frame_address = (unsigned char*)th19_rebase(0x004D715F);

static unsigned char* th19_tool_draw_address = (unsigned char*)th19_rebase(0x004D72C0);

// ---------------------------------------------------------------------------
// Frame interpolation: the stage object's transition state
// ---------------------------------------------------------------------------
//
// The stage object is at [0x5D1A3C] (and the second slot at [0x5D1A38], 0x3638 bytes). Its task
// registration in FUN_004ED1B0 puts two callbacks on the render chain:
//
//   FUN_004EC1B0 -> FUN_004EC1E0 (key 6): at 0x4EC48F, while the stage clear timer at
//                           [stage+0x3614] is above zero, FUN_00404810 subtracts one per render
//                           pass
//   FUN_004EC1C0 -> FUN_004EC550 (key 3): at 0x4EC75B, when that timer is below 30,
//                           FUN_004B9F00 creates the stage clear fade
//
// The game draws once a frame, so those run once a frame; an extra presentation runs the render
// chain again and advances the transition two or three times per game frame. The fade object's own
// timer runs on the update chain, once a frame, so only the stage's transition fields and the
// extra creations matter.
//
// An extra pass puts the transition fields back afterwards, and the fade creation call at
// 0x4EC75B is skipped while an extra is drawing. Only those fields are copied, not the whole
// object: the draw pass may replace pointers the object holds, and putting those back can leave
// the next stage loading with stale handles.
static const ExtraByteRange th19_stage_ranges[] = {
	{ 0x35E4, 0x04 },
	{ 0x3600, 0x24 },
};

static ExtraRangeState th19_stage_states[] = {
	{ (void**)th19_rebase(0x005D1A38), th19_stage_ranges, _countof(th19_stage_ranges), 0x3638 },
	{ (void**)th19_rebase(0x005D1A3C), th19_stage_ranges, _countof(th19_stage_ranges), 0x3638 },
};

// ScreenInf's linear-shake update writes the stage camera offset to these two floats. The game's
// own draw passes copy them into the stage object, so an extra presentation must not start from a
// value left by a previous pass.
static ExtraFloatState th19_shake = { (float*)th19_rebase(0x0062C414), 2 };

// th20
// The plain calls the render block makes into the game
static auto th20_reset_sprite_queue = (void(__fastcall*)(void*))th20_rebase(0x00445A40); // ECX = the sprite manager

static auto th20_draw_sprite_queue = (void(__fastcall*)(void*))th20_rebase(0x004455C0);  // ECX = the sprite manager

static auto th20_flush_sprite_queue = (void(__fastcall*)(void*))th20_rebase(0x004DDA60); // ECX = the renderer (0x5C4D40)

static void** th20_scene = (void**)th20_rebase(0x005B66D8);

static DWORD* th20_render_flag = (DWORD*)th20_rebase(0x005C5AF8);

// Where the user's tool builds its frame and where it draws it (see the comment above)
static unsigned char* th20_tool_frame_address = (unsigned char*)th20_rebase(0x00412A72);

static unsigned char* th20_tool_draw_address = (unsigned char*)th20_rebase(0x00412CEA);

// ---------------------------------------------------------------------------
// Frame interpolation: the stage object's transition state
// ---------------------------------------------------------------------------
//
// The stage object is at [0x5C06A0] (and the second slot at [0x5C069C], 0x336C bytes). Two of its
// tasks are on the render chain (FUN_00473160 registers them with FUN_004123B0):
//
//   FUN_00474860 -> FUN_00472A30 (key 6): at 0x472C57, while the stage clear timer at
//                           [stage+0x3348] is above zero, FUN_00429420(0) subtracts one per
//                           render pass
//   FUN_00474870 -> FUN_00472D10 (key 3): at 0x472FE8, when that timer is below 30,
//                           FUN_004250C0(3, 30, 0, 0, 0, 10) creates the 30 frame fade
//
// The game draws once a frame, so those run once a frame; an extra presentation runs the render
// chain again and advances the transition two or three times per game frame. The fade object's own
// timer runs on the update chain, once a frame, so only the stage's transition fields and the
// extra creations matter.
//
// An extra pass puts the transition fields back afterwards, and the fade creation call at
// 0x472FE8 is skipped while an extra is drawing. Only those fields are copied, not the whole
// object: the draw pass may replace pointers the object holds, and putting those back left the
// next stage loading with stale handles.
static const ExtraByteRange th20_stage_ranges[] = {
	{ 0x331C, 0x04 },
	{ 0x3338, 0x20 },
};

static ExtraRangeState th20_stage_states[] = {
	{ (void**)th20_rebase(0x005C069C), th20_stage_ranges, _countof(th20_stage_ranges), 0x336C },
	{ (void**)th20_rebase(0x005C06A0), th20_stage_ranges, _countof(th20_stage_ranges), 0x336C },
};

// th128 passes the context in EDI and the ANM manager in ESI.
static void __declspec(naked) prepare128() {
	__asm {
		push edi
		mov edi, 004D2E68h
		mov eax, 00434AB0h
		call eax
		pop edi
		ret
	}
}
static void __declspec(naked) flush128() {
	__asm {
		push esi
		mov esi, dword ptr ds:[004D2E50h]
		mov eax, 0045EF60h
		call eax
		pop esi
		ret
	}
}

static unsigned char* const th128_tool_frame_address = (unsigned char*)0x00468434;
static unsigned char* const th128_tool_draw_address = (unsigned char*)0x00468560;

// 0x4046A3 increments the counter just before the fade color. Both stage
// passes also copy the current shake into their own camera.
static const ExtraByteRange ranges128[] = {
	{ 0x2910, 8 }, { 0x37EC, 0x24 }, { 0x3930, 8 }
};
static ExtraRangeState stages128[] = {
	{ (void**)0x4B8924, ranges128, _countof(ranges128), 0x3960 },
	{ (void**)0x4B8928, ranges128, _countof(ranges128), 0x3960 },
};
static ExtraTextState text128 = { (void**)0x4B8920, 0x1C848 };
// 0x4041E7 and 0x40475C read the stage camera. 0x4668C0 clears its
// offset and the ANM origin together, leaving the UI camera untouched.
static ExtraFloatState shake128 = { (float*)0x4D3384, 2 };

// th165 has a single scene. Its draw callbacks still modify the fade
// fields and the stage camera copy. 0x43A750 clears both shake vectors.
static const ExtraByteRange ranges165[] = {
	{ 0x2E8, 8 }, { 0x3350, 4 }, { 0x66B8, 0x24 }
};
static ExtraRangeState stages165[] = {
	{ (void**)0x4B54FC, ranges165, _countof(ranges165), 0x7900 },
	{ (void**)0x4B5500, ranges165, _countof(ranges165), 0x7900 },
};
static ExtraTextState text165 = { (void**)0x4B54F8, 0x1C908 };
static ExtraFloatState shake165 = { (float*)0x4B41C8, 2 };
static ExtraFloatState front165 = { (float*)0x4B3F70, 2 };

namespace FullRedraw {
namespace {
struct Scene {
	D3DVIEWPORT9 viewport;
	D3DMATRIX view;
	D3DMATRIX projection;
	bool transforms;
	DWORD context;
	DWORD offset[2];
	ExtraRangeState stage_inputs[2];
};

// Only the detected executable supplies addresses. Late games relocate their
// addresses at load time, so assemble the table on first use, after DLL startup.
struct TextOps {
	void (*save)();
	void (*restore)();
};

template<ExtraTextState& text>
static TextOps text_ops() {
	return { [] { text.Save(); }, [] { text.Restore(); } };
}

struct Layout {
	TouhouGame game;
	IDirect3DDevice9* (*device)();
	unsigned char* tool_frame;
	unsigned char* tool_draw;
	void (*project)(float);
	void (*restore)();
	ExtraRangeState (&stages)[2];
	TextOps text;
	ExtraFloatState* shake;
	ExtraFloatState* front;
	void (*reset)();
	void (*camera)();
	DWORD* flag;
	void (*prepare)(IDirect3DDevice9*);
	void (*draw)();
	void (*flush)();
	// th10/11 save the render context and queue origin. th18/18.5
	// restore just the origin after flushing the queue and disabling fog.
	void* context;
	void* manager_slot;
	size_t offset;
	DWORD* active_camera; // camera pointer followed by its index
	// Games that hook a single Present site can use the common batch driver.
	void (*capture_objects)();
	bool (*objects_current)();
	void (*measure_sprites)(unsigned frame);
};

static Scene scene;

static void queue_origin(const Layout& layout, bool save) {
	if (!layout.manager_slot)
		return;
	char* manager = *(char**)layout.manager_slot;
	if (!manager)
		return;
	if (save)
		memcpy(scene.offset, manager + layout.offset, sizeof(scene.offset));
	else
		memcpy(manager + layout.offset, scene.offset, sizeof(scene.offset));
}

static void prepare_queue(IDirect3DDevice9* device, void (__fastcall* flush)(void*),
	void** manager, DWORD* flag) {
	flush(*manager);
	*flag = 0;
	device->SetRenderState(D3DRS_FOGENABLE, 0);
}

static const Layout* select_layout() {
	static const Layout layouts[] = {
		{ TouhouGame::Th10, th10_device, th10_tool_frame_address, th10_tool_draw_address,
			th10_project, th10_restore_positions, th10_stage_states,
			{ SaveText10, RestoreText10 }, &th10_shake, nullptr,
			th10_reset_sprite_queue, nullptr, (DWORD*)0x00492378,
			[](IDirect3DDevice9*) { th10_prepare_render(); },
			[] { th10_render_objects(*th10_scene); }, th10_draw_sprite_queue,
			th10_render_context, (void*)th10_sprite_manager, th10_sprite_screen_offset },
		{ TouhouGame::Th11, th11_device, th11_tool_frame_address, th11_tool_draw_address,
			th11_project, th11_restore_positions, th11_stage_states,
			text_ops<th11_text>(), &th11_shake, nullptr,
			th11_reset_sprite_queue, nullptr, (DWORD*)0x004C3C10,
			[](IDirect3DDevice9*) { th11_prepare_render(); },
			[] { th11_render_objects(); }, th11_draw_sprite_queue,
			th11_render_context, (void*)th11_sprite_manager, th11_sprite_screen_offset },
		{ TouhouGame::Th12, th12_device, th12_tool_frame_address, th12_tool_draw_address,
			th12_project, th12_restore_positions, th12_stage_states,
			text_ops<th12_text>(), &th12_shake, nullptr,
			th12_reset_sprite_queue, [] { th12_camera_setup(); }, (DWORD*)0x004CF278,
			[](IDirect3DDevice9*) { th12_prepare_render(); },
			[] { th12_render_objects(); }, th12_draw_sprite_queue,
			nullptr, nullptr, 0 },
		{ TouhouGame::Th128, [] { return *(IDirect3DDevice9**)0x4D2E70; },
			th128_tool_frame_address, th128_tool_draw_address,
			th128_project, th128_restore_positions, stages128,
			text_ops<text128>(), &shake128, nullptr,
			(void(*)())0x45EF20, [] {
				*(DWORD*)0x4D33B4 = 0x4D3184;
				*(DWORD*)0x4D33B8 = 1;
			}, (DWORD*)0x4D37F8,
			[](IDirect3DDevice9*) { prepare128(); },
			[] { ((int(*)())0x468460)(); }, flush128,
			nullptr, (void*)0x4D2E50, 0xB0, (DWORD*)0x4D33B4,
			th128_capture_objects, th128_objects_current, th128_measure_sprites },
		{ TouhouGame::Th13, th13_device, th13_tool_frame_address, th13_tool_draw_address,
			th13_project, th13_restore_positions, th13_stage_states,
			{ SaveText13, RestoreText13 }, &th13_shake, nullptr,
			th13_reset_sprite_queue, [] { th13_camera_setup(); }, (DWORD*)0x004DCF30,
			[](IDirect3DDevice9*) { th13_prepare_render(); },
			[] { th13_render_objects(); }, th13_draw_sprite_queue,
			nullptr, nullptr, 0 },
		{ TouhouGame::Th14, d3d9_hooked_device, th14_tool_frame_address, th14_tool_draw_address,
			th14_project, th14_restore_positions, th14_stage_states,
			text_ops<th14_text>(), &th14_shake_back, &th14_shake_front,
			th14_reset_sprite_queue, [] { th14_camera_setup_fn(th14_camera_object); }, (DWORD*)0x004D9960,
			[](IDirect3DDevice9*) { th14_prepare_render((void*)0x004D8F60); },
			[] { th14_render_objects(); }, [] { th14_draw_sprite_queue(*(void**)0x004F56CC); },
			nullptr, nullptr, 0 },
		{ TouhouGame::Th15, d3d9_hooked_device, th15_tool_frame_address, th15_tool_draw_address,
			th15_project, th15_restore_positions, th15_stage_states,
			text_ops<th15_text>(), &th15_shake, nullptr,
			th15_reset_sprite_queue, [] { th15_camera_setup_fn(th15_camera_object); }, (DWORD*)0x004E81E4,
			[](IDirect3DDevice9*) { th15_prepare_render((void*)0x004E77D0); },
			[] { th15_render_objects(); }, [] { th15_draw_sprite_queue(*(void**)0x00503C18); },
			nullptr, nullptr, 0 },
		{ TouhouGame::Th16, d3d9_hooked_device, th16_tool_frame_address, th16_tool_draw_address,
			th16_project, th16_restore_positions, th16_stage_states,
			text_ops<th16_text>(), &th16_shake, nullptr,
			th16_reset_sprite_queue, [] { th16_camera_setup(th16_camera_object); }, th16_render_flag,
			[](IDirect3DDevice9*) { th16_prepare_render(th16_render_context); },
			[] { th16_render_objects(); }, [] { th16_draw_sprite_queue(*th16_sprite_manager); },
			nullptr, nullptr, 0 },
		{ TouhouGame::Th165, [] { return *(IDirect3DDevice9**)0x4B3B18; }, nullptr, nullptr,
			th165_project, th165_restore_positions, stages165,
			text_ops<text165>(), &shake165, &front165,
			(void(*)())0x46BE60, [] { ((void(__thiscall*)(void*, int))0x408C80)((void*)0x4B3B10, 2); },
			(DWORD*)0x4B451C,
			[](IDirect3DDevice9*) { ((void(__fastcall*)(void*))0x4396F0)((void*)0x4B3B10); },
			[] { ((int(*)())0x4013D0)(); },
			[] { ((void(__fastcall*)(void*))0x46BEB0)(*(void**)0x4ED88C); },
			nullptr, (void*)0x4ED88C, 0xD0, (DWORD*)0x4B41F8,
			th165_capture_objects, th165_objects_current, th165_measure_sprites },
		{ TouhouGame::Th17, d3d9_hooked_device, th17_tool_frame_address, th17_tool_draw_address,
			th17_project, th17_restore_positions, th17_stage_states,
			text_ops<th17_text>(), &th17_shake, nullptr,
			th17_reset_sprite_queue, [] { th17_camera_setup(); }, th17_render_flag,
			[](IDirect3DDevice9*) { th17_prepare_render(th17_scene_object); },
			[] { th17_render_objects(); }, [] { th17_draw_sprite_queue(*th17_sprite_manager); },
			nullptr, nullptr, 0 },
		{ TouhouGame::Th18, d3d9_hooked_device, th18_tool_frame_address, th18_tool_draw_address,
			th18_project, th18_restore_positions, th18_stage_states,
			text_ops<th18_text>(), &th18_shake, nullptr,
			th18_reset_sprite_queue, nullptr, th18_render_flag,
			[](IDirect3DDevice9* device) { prepare_queue(device, th18_draw_sprite_queue, th18_sprite_manager, th18_render_flag); },
			[] { th18_render_objects(); }, [] { th18_draw_sprite_queue(*th18_sprite_manager); },
			nullptr, th18_sprite_manager, th18_sprite_queue },
		{ TouhouGame::Th185, d3d9_hooked_device, th185_tool_frame_address, th185_tool_draw_address,
			th185_project, th185_restore_positions, th185_stage_states,
			text_ops<th185_text>(), nullptr, nullptr,
			th185_reset_sprite_queue, nullptr, th185_render_flag,
			[](IDirect3DDevice9* device) { prepare_queue(device, th185_draw_sprite_queue, th185_sprite_manager, th185_render_flag); },
			[] { th185_render_objects(); }, [] { th185_draw_sprite_queue(*th185_sprite_manager); },
			nullptr, th185_sprite_manager, th185_sprite_queue },
		{ TouhouGame::Th19, th19_device, th19_tool_frame_address, th19_tool_draw_address,
			th19_project, th19_restore_positions, th19_stage_states,
			text_ops<th19_text>(), &th19_shake, nullptr,
			th19_reset_sprite_queue, nullptr, th19_render_flag,
			[](IDirect3DDevice9* device) { prepare_queue(device, th19_draw_sprite_queue, th19_sprite_manager, th19_render_flag); },
			[] { th19_render_objects(); }, [] { th19_draw_sprite_queue(*th19_sprite_manager); },
			nullptr, nullptr, 0 },
		{ TouhouGame::Th20, th20_device, th20_tool_frame_address, th20_tool_draw_address,
			th20_project, th20_restore_positions, th20_stage_states,
			{ SaveText20, RestoreText20 }, nullptr, nullptr,
			[] { th20_reset_sprite_queue(*th20_sprite_manager); }, nullptr, th20_render_flag,
			[](IDirect3DDevice9*) { th20_flush_sprite_queue(th20_renderer); },
			[] { th20_anm_mark_layers_dirty(); Draw20(*th20_scene); }, [] { th20_draw_sprite_queue(*th20_sprite_manager); },
			nullptr, nullptr, 0 },
	};
	const auto game = detect_game();
	for (const auto& layout : layouts)
		if (layout.game == game)
			return &layout;
	return nullptr;
}

static const Layout* current() {
	// Only registered render hooks call this path. Photo games have separate
	// scene snapshots and enter through their original render hooks.
	static const Layout* const layout = select_layout();
	return layout;
}

static void save_scene(const Layout& layout) {
	IDirect3DDevice9* device = layout.device();
	if (device) {
		device->GetViewport(&scene.viewport);
		scene.transforms = SUCCEEDED(device->GetTransform(D3DTS_VIEW, &scene.view)) &&
			SUCCEEDED(device->GetTransform(D3DTS_PROJECTION, &scene.projection));
	}
	if (layout.context)
		scene.context = *(DWORD*)layout.context;
	queue_origin(layout, true);
	// The original draw consumes fade colors and advances timers. Repeats
	// need those inputs as well as the post-draw state used for rollback.
	if (layout.game == TouhouGame::Th128 || layout.game == TouhouGame::Th165) {
		for (size_t i = 0; i < _countof(layout.stages); ++i) {
			auto& input = scene.stage_inputs[i];
			const auto& stage = layout.stages[i];
			if (!input.slot)
				input = { stage.slot, stage.ranges, stage.range_count, stage.object_size };
			extra_range_state_save(&input);
		}
	}
	if (layout.game == TouhouGame::Th10)
		ToolState::WatchFrameReady(layout.tool_frame, layout.tool_draw, th10_tool_plain_byte, true);
	else
		ToolState::WatchFrameReady(layout.tool_frame, layout.tool_draw);

	layout.text.save();
	if (layout.shake)
		extra_float_state_save(layout.shake);
	if (layout.front)
		extra_float_state_save(layout.front);
}

static void draw_scene(const Layout& layout) {
	if (layout.game == TouhouGame::Th10 && !*th10_scene)
		return;
	extra_range_states_save(layout.stages);
	if (scene.stage_inputs[0].slot) {
		for (size_t i = 0; i < _countof(layout.stages); ++i) {
			// Restore consumes the valid flag. Keep the original snapshot for
			// subsequent repeats, and only rewind a stage we can roll back.
			auto input = scene.stage_inputs[i];
			if (input.valid && layout.stages[i].valid)
				extra_range_state_restore(&input);
		}
	}
	in_extra = true;
	if (layout.shake)
		extra_float_state_begin(layout.shake);
	if (layout.front)
		extra_float_state_begin(layout.front);
	layout.draw();
	if (layout.front)
		extra_float_state_end(layout.front);
	if (layout.shake)
		extra_float_state_end(layout.shake);
	if (layout.game == TouhouGame::Th19)
		th19_player_check_draw_cache();
	in_extra = false;
	extra_range_states_restore(layout.stages);
}
}

static bool captured;

static bool interpolation_enabled() {
	return Limiter::InterpolationAllowed() && (Config::Interpolation || Config::InterpolationFPS);
}

void Render9() {
	const auto* selected = current();
	if (!selected)
		return;
	const auto& layout = *selected;
	if (layout.capture_objects) {
		captured = interpolation_enabled();
		if (!captured) {
			layout.draw();
			return;
		}
		layout.capture_objects();
	}
	save_scene(layout);
	if (layout.game == TouhouGame::Th19)
		th19_anm_mark_layers_dirty();
	layout.draw();
	if (layout.game == TouhouGame::Th19)
		th19_text_records_after = th19_text.Count();
}

HRESULT PresentFrame9() {
	const auto& layout = *current();
	auto* device = layout.device();
	LARGE_INTEGER base;
	QueryPerformanceCounter(&base);
	const HRESULT result = d3d9_present_frame(device);
	overlay_mark_presentation();
	Limiter::MarkFrameWorkEnd();
	ToolState::WatchFrameDrawn();

	static unsigned frame = 1;
	++frame;
	const bool eligible = captured && SUCCEEDED(result) && interpolation_enabled() && layout.objects_current();
	captured = false;
	if (eligible)
		layout.measure_sprites(frame);
	FrameInterpolation::Run(eligible, base, [&](float t) {
		using FrameInterpolation::Result;
		if (!layout.objects_current() || device != layout.device())
			return Result::Stop;
		return Present9(t, device) ? Result::Presented : Result::Stop;
	});
	return result;
}

bool Present9(float t, IDirect3DDevice9* device) {
	static const auto game = detect_game();
	if (game == TouhouGame::Th125)
		return PhotoPass125(device, t);
	if (game == TouhouGame::Th143)
		return CameraPass143(t);

	const auto* selected = current();
	if (!selected)
		return false;
	const auto& layout = *selected;
	// A scene change can replace either stage without replacing the ANM
	// manager. Do not replay the previous camera on a newly installed stage.
	for (const auto& input : scene.stage_inputs) {
		if (input.slot && *input.slot != (input.valid ? input.saved_object : nullptr))
			return false;
	}
	if (!device)
		device = layout.device();
	if (!device)
		return false;
	if (FAILED(device->BeginScene()))
		return false;
	DWORD camera[2], origin[2];
	char* manager = nullptr;
	if (layout.active_camera) {
		memcpy(camera, layout.active_camera, sizeof(camera));
		manager = *(char**)layout.manager_slot;
		if (manager)
			memcpy(origin, manager + layout.offset, sizeof(origin));
	}
	// Menus may have replaced both transforms and the viewport since the
	// original object walk. Restore the actual scene before resetting the ANM queue.
	if (scene.transforms) {
		device->SetTransform(D3DTS_VIEW, &scene.view);
		device->SetTransform(D3DTS_PROJECTION, &scene.projection);
	}
	if (scene.viewport.Width)
		device->SetViewport(&scene.viewport);
	if (layout.context) {
		*(DWORD*)layout.context = scene.context;
		queue_origin(layout, false);
	}
	layout.reset();
	if (layout.camera) {
		// Camera setup itself flushes the queue. Clear it on both sides.
		layout.camera();
		layout.reset();
	}
	*layout.flag = 0xFF;
	layout.prepare(device);
	if (!layout.context)
		queue_origin(layout, false);
	ToolState::ReadyToDraw();
	if (layout.context)
		layout.text.restore();
	if (game == TouhouGame::Th10)
		RestoreFps10(true);
	layout.project(t);
	if (!layout.context)
		layout.text.restore();
	draw_scene(layout);
	layout.restore();
	if (game == TouhouGame::Th10)
		RestoreFps10(false);
	layout.flush();
	if (layout.active_camera) {
		memcpy(layout.active_camera, camera, sizeof(camera));
		if (manager && manager == *(char**)layout.manager_slot)
			memcpy(manager + layout.offset, origin, sizeof(origin));
	}
	device->SetTexture(0, nullptr);
	// th165's thprac hook runs just before the original EndScene at 0x4610AA.
	// Extra draws bypass that site, so use the registered callback as in th143.
	if (game == TouhouGame::Th165 && Config::THPGuiUpdateFunc)
		Config::THPGuiUpdateFunc();
	device->EndScene();
	IDirect3DDevice9* hooked = d3d9_hooked_device();
	if (hooked == device || game == TouhouGame::Th19 || (game == TouhouGame::Th20 && hooked))
		d3d9_present_bypassing_hooks();
	else
		d3d9_present_frame(device);
	overlay_mark_presentation();
	return true;
}
}

// These two call sites pass their scene in different registers / stack slots.
int __stdcall Th10FullRedraw::Render(void* scene) {
	if (const auto* layout = FullRedraw::current())
		FullRedraw::save_scene(*layout);
	return th10_render_objects(scene);
}

void __fastcall Th20FullRedraw::Render(void* scene) {
	th20_anm_mark_layers_dirty();
	if (const auto* layout = FullRedraw::current())
		FullRedraw::save_scene(*layout);
	FullRedraw::Draw20(scene);
	th20_text_records_after = th20_text_count();
}
