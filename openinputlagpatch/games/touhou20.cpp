// Touhou 20: Fossilized Wonders v1.00c

#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "patch_util.h"
#include "limiter.h"
#include "d3d9_hook.h"
#include "extra_state.h"
#include "config.h"
#include "overlay.h"
#include "tool_state.h"
#include "player_interpolation.h"
#include "touhou20.h"
#include "anm_layer_index.h"

using namespace Touhou20;

// th20 is built with ASLR enabled, like th19, so the addresses from the disassembly (which all
// assume the default 0x400000 image base) have to be rebased onto the base the executable
// actually got loaded at
static DWORD rebase(DWORD address) {
	static DWORD image_base = (DWORD)GetModuleHandleW(nullptr);
	return image_base + (address - 0x400000);
}

// Like th19, th20 doesn't run its logic once per rendered frame: each update function advances
// the engine's own clock by one frame at a time and only runs the game's logic once that clock
// says a frame has passed. How long a frame is comes from a hardcoded 60fps (0x0056C470 holds
// 60.0), which is read as 1.0 / frame_rate, so disabling the frame limiter alone leaves the
// game running at its original speed no matter what GameFPS is set to.
//
// The addresses below are the 4 byte displacements of the MOVSD/DIVSD instructions that read
// 0x0056C470, so patching them only changes which double the instruction reads. Current thprac
// detects oilp and sends its frame rate and replay speeds through oilp's exported API instead of
// patching 0x00419EAF itself, so every clock read can keep pointing at Limiter::game_fps.
//
// The game's own frame limiter (0x004193E0) reads the constant as well, but it's disabled
// below, so it doesn't have to be patched.
static const DWORD fps_references[] = {
	0x00419A9C, // Sleep based pacer of the update path at 0x00419A50
	0x00419AD2, // the same pacer, second use of the constant
	0x00419C5A, // frame stepping of the update path at 0x00419C20
	0x00419EAF, // frame stepping of the update path at 0x00419DE0
};

static void patch_fps_reference(DWORD address) {
	DWORD location = rebase(address);

	// Only patch if the instruction still reads the engine's frame rate: an unknown build
	// shouldn't get random data written into the middle of its code. The address in the
	// instruction is an absolute one, so it gets relocated along with the executable and has
	// to be rebased before it can be compared
	DWORD frame_rate = rebase(0x0056C470);
	if (*(DWORD*)location != frame_rate) {
		printf("Frame rate reference at 0x%x doesn't look like a known one (found 0x%x), skipping!\n",
			address, *(DWORD*)location);
		return;
	}

	DWORD value = (DWORD)&Limiter::game_fps;
	patch_bytes(location, &value, sizeof(value));
}

// The game paces its frames itself: once its own clock is more than 1.5ms ahead of the current
// time, it sleeps a single millisecond before it gets any work done. That wakeup is far too
// imprecise to pace a frame with (Sleep(1) rarely returns after exactly one millisecond, so the
// frames end up a millisecond or two out of place), so the call is redirected into the patch's
// limiter instead.
//
// The wait uses exactly what the game itself worked out: right before it calls Sleep, the code
// has the time left until its clock says the next frame is due, multiplied by 1000, sitting in
// XMM0 (that's the "more than 1.5ms" it compared just before). Waiting for that means the limiter
// ends up in phase with the game's clock by construction - no schedule of its own that could
// drift - and the game's clock is the thing that decides how fast the game runs anyway.
//
// This replaces a "push 1 / call Sleep", so the argument isn't pushed anymore and the hook takes
// none.
double th20_frame_wait_ms = 0.0;
void th20_frame_wait_impl();

// Set once the game hands its frame pacing over to the limiter (see the frame interpolation
// below). Until it is, the game is running a frame function that paces itself, which is what
// happens while it presents with vsync on - and then the patch's pacing never gets to run.
static bool th20_limiter_ticked = false;

void __declspec(naked) th20_frame_wait() {
	__asm {
		movsd qword ptr [th20_frame_wait_ms], xmm0
		jmp th20_frame_wait_impl
	}
}

void th20_frame_wait_impl() {
	th20_limiter_ticked = true;
	Limiter::TickUntil(th20_frame_wait_ms / 1000.0);
}

static void patch_frame_wait(DWORD address) {
	BYTE* sequence = (BYTE*)rebase(address);

	// push 1 / call dword ptr [Sleep]
	if (sequence[0] != 0x6A || sequence[1] != 0x01 || sequence[2] != 0xFF || sequence[3] != 0x15) {
		printf("Frame wait at 0x%x doesn't look like a known one, skipping!\n", address);
		return;
	}

	BYTE patch[8] = { 0xE8, 0x00, 0x00, 0x00, 0x00, 0x90, 0x90, 0x90 };
	*(DWORD*)(patch + 1) = (DWORD)&th20_frame_wait - ((DWORD)sequence + 5);
	patch_bytes(sequence, patch, sizeof(patch));
}

// Takes over the game's render block and its presents (defined below, after the comment that
// explains what they are)
static void th20_install_interpolation();
static void th20_install_present_polling();
static void th20_install_anm_layer_index();
static void th20_install_anm_render_hook();

// The game has its own replay speed control in ReplayInf::Update: while a replay is playing it
// reads the skip/shoot bits and, every eighth frame, returns 6 to speed playback up. OilP's
// ReplaySkipFPS/ReplaySlowFPS target must be the only replay speed control when this option is on,
// so force that test to take the normal branch. The caller still runs its normal input update.
static void th20_disable_native_replay_speed() {
	BYTE* site = (BYTE*)rebase(0x0050828E);
	if (site[0] != 0x74 || site[1] != 0x2C) {
		printf("th20 native replay speed branch at 0x50828E doesn't look like the known one, skipping!\n");
		return;
	}

	BYTE patch[] = { 0xEB };
	patch_bytes(site, patch, sizeof(patch));
	printf("Replay speed control: disabled th20's native replay speed branch\n");
}

struct Th20InputMethodPatch {
	DWORD address;
	const BYTE* expected;
	const BYTE* replacement;
	size_t size;
};

static auto th20_config_load_original =
	(int(__fastcall*)(void* self, void* unused, const char* path))rebase(0x004DC1C0);
static auto th20_config_write_original =
	(int(__cdecl*)(const char* path, void* data, size_t size))rebase(0x00410E70);
static const DWORD th20_config_base = 0x005C4F08;
static const DWORD th20_input_method_offset = 0x81;

static int __fastcall th20_config_load_hook(void* self, void* unused, const char* path) {
	int result = th20_config_load_original(self, unused, path);
	*((BYTE*)rebase(th20_config_base) + th20_input_method_offset) = 3;
	return result;
}

static int __cdecl th20_config_write_hook(const char* path, void* data, size_t size) {
	if (size == 0xB0 && data == (void*)rebase(th20_config_base))
		*((BYTE*)data + th20_input_method_offset) = 3;
	return th20_config_write_original(path, data, size);
}

static bool th20_is_call_to(DWORD site_address, DWORD target_address) {
	const BYTE* site = (const BYTE*)rebase(site_address);
	const DWORD site_runtime = rebase(site_address);
	const DWORD target_runtime = rebase(target_address);
	return site[0] == 0xE8 && *(const DWORD*)(site + 1) == target_runtime - site_runtime - 5;
}

static void th20_install_config_persistence() {
	static const DWORD load_call = 0x0041E8EF;
	static const DWORD write_calls[] = {
		0x0041AAE6,
		0x004DC467,
		0x004DD987,
	};

	if (!th20_is_call_to(load_call, 0x004DC1C0)) {
		printf("th20 config load call at 0x%x doesn't look like the known one, skipping Input Method persistence!\n",
			load_call);
		return;
	}
	for (DWORD call : write_calls) {
		if (!th20_is_call_to(call, 0x00410E70)) {
			printf("th20 config write call at 0x%x doesn't look like the known one, skipping Input Method persistence!\n",
				call);
			return;
		}
	}

	patch_call(rebase(load_call), (void*)&th20_config_load_hook);
	for (DWORD call : write_calls)
		patch_call(rebase(call), (void*)&th20_config_write_hook);
}

// th20 chooses its input method in the automatic path, both windowed and fullscreen device
// creation, the device-reset path, the setting 2 flag, and the setting 1 Sleep path. These
// checks run again after the game loads its configuration, so redirect every one of them to
// the result of setting 3 instead of relying on one write to the setting variable.
static void th20_force_fast_input_method() {
	static const BYTE sleep[] = { 0x0F, 0x85, 0x9A, 0x00, 0x00, 0x00 };
	static const BYTE sleep_patch[] = { 0xE9, 0x9A, 0x00, 0x00, 0x00, 0x90 };
	static const BYTE automatic[] = { 0x74, 0x09 };
	static const BYTE automatic_patch[] = { 0xEB, 0x09 };
	static const BYTE normal[] = { 0x75, 0x09 };
	static const BYTE normal_patch[] = { 0x90, 0x90 };
	static const BYTE fullscreen[] = { 0x74, 0x06 };
	static const BYTE fullscreen_patch[] = { 0xEB, 0x06 };
	static const BYTE reset[] = { 0x75, 0x18 };
	static const BYTE reset_patch[] = { 0x90, 0x90 };
	static const BYTE special[] = { 0x75, 0x17 };
	static const BYTE special_patch[] = { 0xEB, 0x17 };
	static const Th20InputMethodPatch patches[] = {
		{ 0x00419A74, sleep, sleep_patch, sizeof(sleep) },
		{ 0x0041C523, automatic, automatic_patch, sizeof(automatic) },
		{ 0x0041C538, normal, normal_patch, sizeof(normal) },
		{ 0x0041C58E, fullscreen, fullscreen_patch, sizeof(fullscreen) },
		{ 0x0041C762, reset, reset_patch, sizeof(reset) },
		{ 0x0041CDC2, special, special_patch, sizeof(special) },
	};

	for (const Th20InputMethodPatch& patch : patches) {
		if (memcmp((void*)rebase(patch.address), patch.expected, patch.size) != 0) {
			printf("th20 input latency branch at 0x%x doesn't look like the known one, skipping forced fast mode!\n",
				patch.address);
			return;
		}
	}

	for (const Th20InputMethodPatch& patch : patches)
		patch_bytes(rebase(patch.address), (void*)patch.replacement, patch.size);
}

void th20_install_patches() {
	th20_force_fast_input_method();
	th20_install_config_persistence();
	{
		// Make the game's frame limiter return immediately, exactly like on th19 - it's called
		// from the update paths that render, and our limiter (ticked from the wait the game
		// itself would sleep in, at 0x00419E66) takes over its job
		BYTE patch[] = { 0xC3 };
		patch_bytes(rebase(0x004193E0), patch, sizeof(patch));
	}
	{
		// The engine starts reading its frame rate long before the limiter is ticked for the
		// first time, so start it off with the configured value
		Limiter::game_fps = (double)Config::GameFPS;
	}
	{
		// Run the engine's clock at GameFPS instead of its hardcoded 60
		for (DWORD reference : fps_references)
			patch_fps_reference(reference);

		// Let the limiter do the waiting for the frames instead of the game's own Sleep(1)
		patch_frame_wait(0x00419E66);
	}
	if (Config::D3D9Ex) {
		// Redirect the Direct3DCreate9 call (0x0041C335 calls the d3d9.dll import thunk).
		// The IAT is being hooked as well, but thcrap hooks Direct3DCreate9 in the same place,
		// so this makes sure our hook is the one that gets called
		patch_call(rebase(0x0041C335), Direct3DCreate9_hook);
	}
	if (Config::ReplaySpeedControl)
		th20_disable_native_replay_speed();
	if (Config::BetterRenderPipeline)
		th20_install_anm_layer_index();
	if (Config::Interpolation || Config::InterpolationFPS) {
		th20_install_interpolation();
	} else {
		if (Config::BetterRenderPipeline)
			th20_install_anm_render_hook();
		if (Config::ReplaySpeedControl)
			th20_install_present_polling();
	}
}

// The game runs replay playback as its own app state, which is what this checks before it lets
// the replay keys change the framerate: a replay playing back is state 2 with the replay file
// object loaded, the other states are the menus, a normal game and so on.
static const int replay_state = 2;

static bool th20_paused();

FPSTarget th20_replay_callback() {
	if (*(int*)rebase(0x005C6128) != replay_state || *(DWORD*)rebase(0x005C60FC) == 0)
		return FPSTarget::Game;

	if (th20_paused())
		return FPSTarget::Game;

	// While a replay plays back, the input state holds the recorded inputs, which is exactly
	// what the game's own fast forward and slow down go by: the shoot key skips ahead (like on
	// th17 and th18, holding ctrl does nothing in these games) and the focus key slows down
	auto input = *(DWORD*)rebase(0x005B88B4);
	if (input & InputState::Focus)
		return FPSTarget::ReplaySlow;
	else if (input & InputState::Shoot)
		return FPSTarget::ReplaySkip;
	return FPSTarget::Game;
}

// ---------------------------------------------------------------------------
// Frame interpolation, stage 0: extra presentations
// ---------------------------------------------------------------------------
//
// th20 runs on the engine th19 does, so a frame is laid out the same way: the game draws a sprite
// queue, updates every object, draws the objects into the queue and presents the result once. The
// main loop is FUN_0041E7D0, and the frame function it runs is FUN_00419DE0 (the one it picks at
// 0x41EBA3); when bit 2 of [0x5B87E8] is set it runs FUN_00419C20 instead (0x41EB4F), and when
// [0x5C4E58] is 1 and [0x5C4F84] is 0 it runs FUN_0041A030 (0x41EB83). All three hold the same
// frame with a different tail, and all three are taken over below.
//
// A frame walks the game's objects twice. The update walk FUN_00412810 (`mov ecx, [0x5B66D8h]` at
// 0x419EE2; its `ret` is at 0x412A72) moves them, and the render walk FUN_00412AA0 (called at
// 0x419F91; its `ret` is at 0x412CEA) draws them into the sprite queue. Those two `ret`s are what
// thprac's th20 module hooks with its two EHOOK_DY calls (0x12A72 and 0x12CEA, the same addresses
// without the image base): it builds its overlay frame from the first and draws it from the
// second, so they are where the tool's frame is watched from (see tool_state.h).
//
// The render block sits right after the update walk in every frame function
// (0x419F4E..0x419FE3 in FUN_00419DE0, 0x419CF8..0x419D8D in FUN_00419C20 and 0x41A0C9..0x41A15E
// in FUN_0041A030) and is always the same:
//
//   mov ecx, 5C4D40h / call 00412730      the renderer, whose +8 is the D3D9 device (thprac's
//                                         D3D_DEVICE is 0x1C4D48, i.e. that same +8)
//   CALL [device+0xA4]                    BeginScene
//   mov ecx, [005C0028h] / call 00445A40  reset the sprite queue
//   mov dword [005C5AF8h], 0FFh           the flag the block raises
//   mov ecx, 5C4D40h / call 004DDA60      flush the queue if one is pending, then
//                                         SetRenderState(D3DRS_FOGENABLE, 0)
//   mov ecx, [005B66D8h] / call 00412AA0  draw every object, which fills the queue
//   mov ecx, [005C0028h] / call 004455C0  draw the sprite queue
//   CALL [device+0x104]                   SetTexture(0, NULL)
//   CALL [device+0xA8]                    EndScene
//
// so an extra presentation is that block run again, exactly the way th19's extras run th19's
// block. Nothing in the frame functions sets a transform (the menus do, so whatever the scene was
// drawn with is read off the device in the render hook below and put back for every extra
// presentation), and the queue is drawn at the coordinates the objects are queued with, so there
// is no pair of floats to put back the way th18 had.
//
// The presents are laid out identically at all three call sites, 39 bytes each:
//
//   B9 40 4D 5C 00     mov ecx, 5C4D40h    <- the hook goes over these 5 bytes
//   E8 ..              call 00412730       the renderer, which returns the device
//   89 45 ??           mov [ebp+?], eax
//   8B 4? ??           mov ?, [ebp+?]
//   8B 0?              mov ?, [?]          the device's vtable
//   8B 4? 44           mov ?, [?+44h]      Present
//   89 4D/55 ??        mov [ebp+?], ?
//   6A 00 x4           push 0 x4
//   8B 4? ??           mov ?, [ebp+?]
//   50/51/52           push ?
//   FF 55 ??           call [ebp+?]
//
// Every one of the five arguments is pushed inside those 39 bytes, so skipping the whole setup
// leaves the stack the way the game expects, and the hook's return value lands in eax - which is
// exactly where the `test eax, eax` right after the call reads it, to notice a lost device.

// The plain calls the render block makes into the game
static auto th20_reset_sprite_queue = (void(__fastcall*)(void*))rebase(0x00445A40); // ECX = the sprite manager
static auto th20_draw_sprite_queue = (void(__fastcall*)(void*))rebase(0x004455C0);  // ECX = the sprite manager
static auto th20_flush_sprite_queue = (void(__fastcall*)(void*))rebase(0x004DDA60); // ECX = the renderer (0x5C4D40)
static auto th20_render_objects = (void(__fastcall*)(void*))rebase(0x00412AA0);     // ECX = the scene ([0x5B66D8])

// The manager whose queue the block resets and draws, the renderer it asks for the device, the
// scene the render walk draws, and the dword the block raises
static void** th20_sprite_manager = (void**)rebase(0x005C0028);
static void* th20_renderer = (void*)rebase(0x005C4D40);
static void** th20_scene = (void**)rebase(0x005B66D8);
static DWORD* th20_render_flag = (DWORD*)rebase(0x005C5AF8);

// The three calls that run the scene's draw walk, one for each frame function
static const DWORD th20_render_call_sites[] = {
	0x00419D3B, // FUN_00419C20
	0x00419F91, // FUN_00419DE0
	0x0041A10C, // FUN_0041A030
};

// What the scene is drawn with, taken off the device in the render hook (the frame functions never
// set it, but the menus do, so an extra presentation has to put back whatever the scene that was
// just drawn used)
static D3DVIEWPORT9 th20_scene_viewport = {};
static D3DMATRIX th20_scene_view = {};
static D3DMATRIX th20_scene_projection = {};
static bool th20_scene_transforms = false;

// Where the user's tool builds its frame and where it draws it (see the comment above)
static unsigned char* th20_tool_frame_address = (unsigned char*)rebase(0x00412A72);
static unsigned char* th20_tool_draw_address = (unsigned char*)rebase(0x00412CEA);

// The device the frame is drawn with. That is the one the patch hooked, and the game's own device
// is the same object (the renderer's +8, the pointer thprac's D3D_DEVICE names) - so if the
// patch's own D3D9 hook isn't in (Config::D3D9Ex is off), the game's is used instead and the frame
// is still presented, just without the extra presentations.
static IDirect3DDevice9* th20_device() {
	IDirect3DDevice9* device = d3d9_hooked_device();
	if (device == nullptr && th20_renderer != nullptr)
		device = *(IDirect3DDevice9**)((char*)th20_renderer + 8);
	return device;
}

// ---------------------------------------------------------------------------
// The ANM layer index
// ---------------------------------------------------------------------------
//
// The game registers 50 draw callbacks, each for one layer. A callback scans the primary and the
// secondary animation list for the animations whose layer maps to it, so one presentation walks
// the two lists about 50 times. The interpolation repeats that walk for every extra presentation.
//
// Build the layer partition once before a render walk instead. The buckets live outside the
// animations; this build's destructor treats Animation+550 as an invariant and hangs while it is
// nonzero, so the index must not use a spare field in the VM.

struct Th20AnimationLink {
	void* animation;
	Th20AnimationLink* next;
	Th20AnimationLink* previous;
	void* owner;
	void* iterator;
};

struct Th20AnimationList {
	Th20AnimationLink sentinel;
	Th20AnimationLink* tail;
};

static_assert(sizeof(Th20AnimationLink) == 0x14, "th20 animation link layout changed");
static_assert(sizeof(Th20AnimationList) == 0x18, "th20 animation list layout changed");

static const size_t th20_anm_layer = 0x14;
static const size_t th20_anm_retired = 0x570;
static const size_t th20_anm_scratch_link = 0x500;
static const unsigned int th20_anm_layer_count = 56;

// The original scratch-list helpers. These are the same calls the game makes from
// sub_44A090/sub_44A210, so the temporary list and the links it uses keep their original shape.
static auto th20_anm_initialize_list =
	(void*(__fastcall*)(void*, void*, int))rebase(0x0044A640);
static auto th20_anm_initialize_link =
	(void*(__fastcall*)(void*, void*, void*))rebase(0x0044A670);
static auto th20_anm_append_link =
	(int(__fastcall*)(void*, void*, void*))rebase(0x00411EA0);

static AnmLayerSortedIndex th20_anm_primary;
static AnmLayerSortedIndex th20_anm_secondary;
static bool th20_anm_layers_dirty = true;
static bool th20_anm_index_overflow;
static void* th20_anm_index_group;
static unsigned int th20_anm_primary_count;
static unsigned int th20_anm_secondary_count;
static unsigned int th20_anm_index_rebuilds;
static unsigned int th20_anm_index_patched;
static bool th20_anm_index_reuse;

static int th20_anm_primary_layer(int layer) {
	if (layer >= 46 && layer <= 53)
		layer -= 17;
	else if (layer == 45)
		layer = 26;
	return layer >= 0 && layer < (int)th20_anm_layer_count ? layer : -1;
}

static int th20_anm_secondary_layer(int layer) {
	if (layer >= 29 && layer <= 36)
		return layer + 17;
	return layer == 26 ? 45 : 47;
}

static bool th20_anm_live(const void* animation) {
	return animation != nullptr &&
		*(const unsigned int*)((const char*)animation + th20_anm_retired) == 0;
}

static int th20_anm_effective_layer(const void* animation, bool secondary) {
	const int layer = *(const int*)((const char*)animation + th20_anm_layer);
	return secondary ? th20_anm_secondary_layer(layer) : th20_anm_primary_layer(layer);
}

static void th20_anm_walk_list(Th20AnimationList* list, bool secondary,
		AnmLayerSortedIndex& index, bool count, unsigned int& total) {
	for (Th20AnimationLink* node = list->sentinel.next; node != nullptr; node = node->next) {
		void* animation = node->animation;
		if (!th20_anm_live(animation))
			continue;

		int layer = th20_anm_effective_layer(animation, secondary);
		if (layer < 0)
			continue;

		++total;
		if (count)
			index.Count((unsigned int)layer);
		else
			index.Add((unsigned int)layer, animation);
	}
}

static void th20_anm_rebuild_index(void* group) {
	Th20AnimationList* lists = (Th20AnimationList*)group;
	th20_anm_primary.Clear();
	th20_anm_secondary.Clear();
	th20_anm_primary_count = 0;
	th20_anm_secondary_count = 0;
	th20_anm_index_overflow = false;
	th20_anm_index_group = group;
	th20_anm_layers_dirty = false;
	if (lists == nullptr)
		return;

	th20_anm_walk_list(&lists[0], false, th20_anm_primary, true, th20_anm_primary_count);
	th20_anm_walk_list(&lists[1], true, th20_anm_secondary, true, th20_anm_secondary_count);
	if (th20_anm_primary_count > AnmLayerSortedIndex::kMaxEntries ||
		th20_anm_secondary_count > AnmLayerSortedIndex::kMaxEntries) {
		th20_anm_index_overflow = true;
		return;
	}

	th20_anm_primary.Prepare();
	th20_anm_secondary.Prepare();
	unsigned int unused = 0;
	th20_anm_walk_list(&lists[0], false, th20_anm_primary, false, unused);
	th20_anm_walk_list(&lists[1], true, th20_anm_secondary, false, unused);
	++th20_anm_index_rebuilds;
}

// The original walk, kept for the overflow case and for layers no callback owns.
static int th20_anm_select_scan(Th20AnimationList* lists, int layer, bool secondary) {
	th20_anm_initialize_list(&lists[2], nullptr, 0);
	Th20AnimationList* source = &lists[secondary ? 1 : 0];
	int selected = 0;
	for (Th20AnimationLink* node = source->sentinel.next; node != nullptr; node = node->next) {
		void* animation = node->animation;
		if (!th20_anm_live(animation))
			continue;

		if (th20_anm_effective_layer(animation, secondary) != layer)
			continue;

		void* link = (char*)animation + th20_anm_scratch_link;
		th20_anm_initialize_link(link, nullptr, animation);
		th20_anm_append_link(&lists[2], nullptr, link);
		++selected;
	}
	return selected;
}

static int th20_anm_select_index(Th20AnimationList* lists, int layer, bool secondary) {
	if (lists == nullptr)
		return 0;
	if (th20_anm_index_group != lists)
		th20_anm_layers_dirty = true;
	if (!th20_anm_index_reuse)
		th20_anm_layers_dirty = true;
	if (th20_anm_layers_dirty)
		th20_anm_rebuild_index(lists);

	if (th20_anm_index_overflow || layer < 0 || layer >= (int)th20_anm_layer_count)
		return th20_anm_select_scan(lists, layer, secondary);

	th20_anm_initialize_list(&lists[2], nullptr, 0);
	AnmLayerSortedIndex& index = secondary ? th20_anm_secondary : th20_anm_primary;
	unsigned int begin = index.Begin((unsigned int)layer);
	unsigned int end = index.End((unsigned int)layer);
	int selected = 0;
	for (unsigned int i = begin; i < end; ++i) {
		void* animation = index.At(i);
		if (!th20_anm_live(animation))
			continue;

		if (th20_anm_effective_layer(animation, secondary) != layer)
			continue;

		void* link = (char*)animation + th20_anm_scratch_link;
		th20_anm_initialize_link(link, nullptr, animation);
		th20_anm_append_link(&lists[2], nullptr, link);
		++selected;
	}
	return selected;
}

static int __fastcall th20_anm_select_primary(void* group, void*, int layer) {
	return th20_anm_select_index((Th20AnimationList*)group, layer, false);
}

static int __fastcall th20_anm_select_secondary(void* group, void*, int layer) {
	return th20_anm_select_index((Th20AnimationList*)group, layer, true);
}

static void th20_anm_mark_layers_dirty() {
	th20_anm_layers_dirty = true;
}

static void __fastcall th20_anm_render_hook(void* scene) {
	th20_anm_mark_layers_dirty();
	th20_render_objects(scene);
}

// The menus' text manager and its record count (defined below, after the comment that explains
// what they are); the render hook needs them before the game's own pass of the walk
static void* th20_text_object;
static const size_t th20_text_record_count = 0x1A1BC;
static unsigned int th20_text_records;        // when the game's own pass of the walk started
static unsigned int th20_text_records_after;  // ...and what that pass left behind
static unsigned int th20_text_records_end;    // ...and what the whole frame left behind
static unsigned int th20_text_count();
static void th20_text_records_save();

// ---------------------------------------------------------------------------
// The screen shake
// ---------------------------------------------------------------------------
// The game shakes the screen by adding a pair of offsets to what the stage's background layers draw
// with: two Float2s, one per layer, at 0xE950E4 and 0xE95250. They were found by diffing the
// process's writable data around a shaking spell - each pair goes from (+-6,+-6) to (0,0) inside the
// game's own draw pass, and the first vertex of the sprite queue moves by exactly that much in the
// pass that loses it.
//
// The clear is deliberate on the game's part: a pass applies the offset and then zeroes it, so the
// next pass does not apply it twice. That is fine for a game that draws once per frame, but an extra
// presentation starts from the cleared value and draws the frame without any shake - one shaken
// picture and two still ones per frame, which is what made the shake read as weaker.
//
// The values are therefore taken where the game's own pass starts and put back around every extra
// pass, the same way th08's AnmManager::screenShakeOffset is handled (games/touhou8.cpp,
// th8_scene_shake). They are plain struct fields in the object heap, so there is no vtable in front
// of them to walk from; the addresses are checked before use (committed, writable, small finite
// values) and nothing is written when they do not look right, so a build where the layout moved
// loses the shake instead of corrupting something.
static ExtraFloatState th20_shake_back = { (float*)0x00E950E4, 2 };
static ExtraFloatState th20_shake_front = { (float*)0x00E95250, 2 };
static bool th20_shake_fields_ok;

static bool th20_shake_fields_readable() {
	ExtraFloatState* const states[2] = { &th20_shake_back, &th20_shake_front };
	for (int s = 0; s < 2; ++s) {
		for (int i = 0; i < states[s]->count; ++i) {
			MEMORY_BASIC_INFORMATION info = {};
			if (VirtualQuery(states[s]->address + i, &info, sizeof(info)) != sizeof(info))
				return false;
			if (info.State != MEM_COMMIT || (info.Protect & (PAGE_READWRITE | PAGE_WRITECOPY)) == 0)
				return false;
			const float value = states[s]->address[i];
			if (!(value > -100.0f && value < 100.0f))
				return false;
		}
	}
	return true;
}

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
static const size_t th20_stage_ranges[][2] = { { 0x3318, 0x08 }, { 0x3340, 0x20 } };
static const size_t th20_stage_range_count = sizeof(th20_stage_ranges) / sizeof(th20_stage_ranges[0]);
static const size_t th20_stage_saved_size = 0x28;
static void** const th20_stage_slots[2] = { (void**)rebase(0x005C069C), (void**)rebase(0x005C06A0) };
static unsigned char* th20_stage_saved[2];
static bool th20_stage_saved_valid[2];
static bool th20_in_extra;

static void th20_stage_save() {
	for (int i = 0; i < 2; ++i) {
		th20_stage_saved_valid[i] = false;
		void* stage = *th20_stage_slots[i];
		if (stage == nullptr)
			continue;
		if (th20_stage_saved[i] == nullptr)
			th20_stage_saved[i] = (unsigned char*)malloc(th20_stage_saved_size);
		if (th20_stage_saved[i] == nullptr)
			continue;
		size_t offset = 0;
		for (size_t r = 0; r < th20_stage_range_count; ++r) {
			memcpy(th20_stage_saved[i] + offset, (char*)stage + th20_stage_ranges[r][0],
				th20_stage_ranges[r][1]);
			offset += th20_stage_ranges[r][1];
		}
		th20_stage_saved_valid[i] = true;
	}
}

static void th20_stage_restore() {
	for (int i = 0; i < 2; ++i) {
		void* stage = *th20_stage_slots[i];
		if (!th20_stage_saved_valid[i] || stage == nullptr)
			continue;
		size_t offset = 0;
		for (size_t r = 0; r < th20_stage_range_count; ++r) {
			memcpy((char*)stage + th20_stage_ranges[r][0], th20_stage_saved[i] + offset,
				th20_stage_ranges[r][1]);
			offset += th20_stage_ranges[r][1];
		}
		th20_stage_saved_valid[i] = false;
	}
}

static void (__cdecl* th20_fade_create)(int mode, int duration, int a3, int a4, int a5, int a6) =
	(void(__cdecl*)(int, int, int, int, int, int))rebase(0x004250C0);

static void __cdecl th20_fade_create_extra_guard(int mode, int duration, int a3, int a4, int a5, int a6) {
	if (th20_in_extra)
		return;
	th20_fade_create(mode, duration, a3, a4, a5, a6);
}

// Remembers what the scene is about to be drawn with, then lets the game's own render run exactly
// as it always did
static void __fastcall th20_render_hook(void* scene) {
	th20_anm_mark_layers_dirty();

	IDirect3DDevice9* device = th20_device();
	if (device != nullptr) {
		device->GetViewport(&th20_scene_viewport);
		th20_scene_transforms = SUCCEEDED(device->GetTransform(D3DTS_VIEW, &th20_scene_view)) &&
			SUCCEEDED(device->GetTransform(D3DTS_PROJECTION, &th20_scene_projection));
	}

	// The tool's frame is built by now (it runs from the update walk's return, before this) but not
	// drawn yet (that happens on the return of the render below): the point to watch it from
	ToolState::WatchFrameReady(th20_tool_frame_address, th20_tool_draw_address);

	// How much text the manager holds before the game's own pass of the walk appends anything, and
	// what it holds once that pass has run - the extra presentations put the first back and have to
	// come out at the second (see the menus' text above)
	th20_text_records_save();
	// The shake the game's own pass is about to apply and clear (see the screen shake comment above)
	th20_shake_fields_ok = th20_shake_fields_readable();
	if (th20_shake_fields_ok) {
		extra_float_state_save(&th20_shake_back);
		extra_float_state_save(&th20_shake_front);
	}
	th20_render_objects(scene);
	th20_text_records_after = th20_text_count();
}

// ---------------------------------------------------------------------------
// Frame interpolation, stage 1: project the bullets forward
// ---------------------------------------------------------------------------
//
// The bullet manager is the object the side table holds at 0x5BA568 (one record every 0x30
// bytes: the record's +0 is the manager and its +4 the player, the same shape th19 has). The
// thing that builds it is FUN_00480FA0: it loads bullet.anm into it, stores itself into the side
// record through FUN_004117A0 (which is `*record = this`), makes a pool of 2000 bullets of 0x528
// bytes at +0x60 (FUN_0047C6A0 is `this + count * 0x528`), and registers the two tasks the game
// drives it with - the update FUN_004849D0 (id 0x26) and the draw FUN_00485310 (id 0x29).
//
// The bullets in play are the ones on the six layer chains the update walk FUN_0047D600 builds
// every frame: the heads are at manager+0x14 (the tails at +0x2C), one chain per layer, threaded
// through bullet+0x60, and the layer a bullet belongs to is at +0x44 - all of that read out of
// FUN_0047D600 itself and confirmed by the draw walk (see below). That walk is the only thing
// that moves bullets, and the extra presentations only run the render walk, so a bullet is never
// stepped twice by them.
//
// A bullet keeps its position at +0x64 (three floats) and its velocity at +0x70 (three), and
// FUN_00485B60 (the per bullet update, which the walk reaches through FUN_0047D960) moves it like
// this:
//
//   state 1     position += velocity * the global scale at [0x5AEFE4]
//   state 2/3   position += velocity / 2
//
// The global the first one uses is not the per frame setting th18 had: before it moves a bullet
// whose state (+0x50) isn't 2, 3 or 4 the update copies that bullet's own two factors into it
// ([bullet+0x4D8] * [bullet+0x4E8], at the top of FUN_00485B60) and puts the old value back when
// it is done, so the scale a bullet moves by is the one it carries. The states 2, 3 and 4 never
// get that copy and divide their velocity by 2 instead, which is the half step the other games'
// states take - so the state is worked out per bullet here rather than the global being read (a
// scratch the sub-functions write, not the per frame setting).
//
// The sprites are the other half: the draw walk draws each of the six chains (FUN_0047DC90 calls
// FUN_0047DB70 once per layer) and FUN_0047DB70, for every bullet on its chain, copies
// bullet+0x64/+0x68/+0x6C into the sprite object it keeps at bullet+0x1C (at sprite+0x5BC). That
// copy happens inside the render walk the extra presentations replay, so moving the bullet's own
// position is all an extra presentation has to do, exactly like th19's bullets - there is no
// second copy to chase.

// In the side table: how far apart its records are, and the most of them to look at (th19 has two
// sides; this game has one player, but the engine's table is the same one, so the walk below takes
// every record it finds a manager in rather than assuming an index)
static char* th20_side_table = (char*)rebase(0x005BA568);
static const size_t th20_side_stride = 0x30;
static const size_t th20_side_max = 8;

// In a bullet manager: the six layer chains the update walk builds (heads, then tails) and the
// number of bullets it walked. In a bullet: where it is, where it is going, what it is doing, the
// two factors the game copies into the global scale before moving it, and the flags
static const size_t th20_bullet_layers = 6;
static const size_t th20_bullet_layer_head = 0x14;
static const size_t th20_bullet_layer_tail = 0x2C;
static const size_t th20_bullet_layer_next = 0x60;
static const size_t th20_bullet_count = 0x44;
static const size_t th20_bullet_layer = 0x44;
static const size_t th20_bullet_position = 0x64;
static const size_t th20_bullet_velocity = 0x70;
static const size_t th20_bullet_flags = 0x14;     // 0x200 holds it (it is neither moved nor drawn)
static const size_t th20_bullet_state = 0x50;
static const size_t th20_bullet_scale_a = 0x4D8;  // the two factors the game copies into the
static const size_t th20_bullet_scale_b = 0x4E8;  // global scale before it moves the bullet
static const size_t th20_bullet_pool_max = 2000;  // the pool FUN_00480FA0 makes

// How many of the game's updates it runs per rendered frame, minus one (the game never writes it)
static unsigned char* th20_frames_per_render = (unsigned char*)rebase(0x005C4F84);
// The game's own thread/state object, whose flags say whether the picture is held
static void** th20_game_thread = (void**)rebase(0x005BA828);
static const size_t th20_thread_flags = 0xE8;

// Whether a pointer looks like something that can be read, so a read that has gone stale can't
// take the game down
static bool th20_readable(const void* pointer, size_t size) {
	const DWORD address = (DWORD)pointer;
	return address > 0x10000 && address < 0x7FFF0000 && !IsBadReadPtr(pointer, size);
}

// Whether the picture is held: the bullet tasks stop for these flags (FUN_004849D0 returns early
// for the low bits, FUN_00485310 for bit 2, and FUN_0047D600 skips a bullet's update for 0x800),
// and a picture the game is not updating must not be moved forward either
static bool th20_bullets_held() {
	void* thread = *th20_game_thread;
	if (thread == nullptr)
		return false;
	const unsigned int flags = *(unsigned int*)((char*)thread + th20_thread_flags);
	return ((flags | (flags >> 2)) & 1) != 0 || (flags & 4) != 0 || (flags & 0x800) != 0;
}

// The game thread raises bit 4 when the pause menu opens and clears it when the menu closes.
static bool th20_paused() {
	void* thread = *th20_game_thread;
	return thread != nullptr &&
		(*(unsigned int*)((char*)thread + th20_thread_flags) & 0x10) != 0;
}

// The scale a bullet moves by: the one the game copies into its global scale before moving it, or
// the half step the states that never get that copy take
static float th20_bullet_step_scale(const void* bullet) {
	const int state = *(const int*)((const char*)bullet + th20_bullet_state);
	if (state == 2 || state == 3 || state == 4)
		return 0.5f;

	float scale = *(const float*)((const char*)bullet + th20_bullet_scale_a) *
		*(const float*)((const char*)bullet + th20_bullet_scale_b);
	if (!(scale > 0.0f) || scale > 2.0f)
		scale = 1.0f;
	return scale;
}

// The side records that hold a bullet manager, for the diagnostics: how many were found and how
// many bullets they say they walked (the managers' own counts are an independent way to tell a
// walk that stopped early from an empty stage)
static char* th20_bullet_managers[th20_side_max];
static size_t th20_bullet_manager_count;
static unsigned int th20_bullets_managers_say;

// A manager, if the record holds one that looks like the ones this was written for: its count is
// within the pool it made, and the layer heads are readable
static char* th20_bullet_manager(size_t side) {
	char* manager = *(char**)(th20_side_table + th20_side_stride * side);
	if (manager == nullptr)
		return nullptr;
	if (!th20_readable(manager + th20_bullet_count, 4) ||
		!th20_readable(manager + th20_bullet_layer_head + th20_bullet_layers * sizeof(DWORD), 4))
		return nullptr;
	const unsigned int count = *(const unsigned int*)(manager + th20_bullet_count);
	if (count > th20_bullet_pool_max + 1)
		return nullptr;
	return manager;
}

// The bullets a presentation moved, where they were, so it can put them back. Both sides together
// can have 2000 bullets each, so a little more than that is the most this list can hold; only the
// bullets that were saved are moved, so a list that somehow grew past that would only cost the
// projection of the bullets at its end.
static const size_t th20_bullets_saved_max = th20_bullet_pool_max * 2;
struct Th20SavedBullet {
	float* position;      // in the bullet: where it is
	float position_value[3];
};
static Th20SavedBullet th20_saved_bullets[th20_bullets_saved_max];
static size_t th20_saved_bullets_count;

// What the last presentation projected, for the diagnostics (see th20_diag_dump)
static unsigned int th20_bullets_in_play;
static unsigned int th20_bullets_moved;

static void th20_bullet_find_managers();

// ---------------------------------------------------------------------------
// Frame interpolation, stage 1: the player
// ---------------------------------------------------------------------------
//
// The player is the object the side table holds at +4 (0x5BA56C, thprac's PLAYER_PTR), and it is a
// big one, the same kind of object as th19's PlayerInf: its own fields go past +0x14854, and
// thprac's th20 module reaches a per character timer at player+0x22B4+0x12580 and the per
// character cycle at player+0x684+0x12C*i, neither of which makes sense for anything else.
//
// Where it keeps its position was measured rather than read: while it was being played the whole
// object was watched for floats that move, and three x's came out with the same value and the same
// largest step of 4.5 pixels a frame (the player's speed - th19's player moves 4.5 as well):
// +0x614, +0x5E4 and +0x694. Two of them are the same point in the coordinates other parts of the
// game want: the y at +0x5E4 is 32 more than the y at +0x614 and the one at +0x694 is 32 less,
// which is the field's own offset from the top of the picture. The function at 0x4F7430 - the one
// thprac's th20 module hooks as its player state - writes the position as a vec3 at +0x614
// (0x4F74D1 adds 614h to the player and the three stores after it write the vector), which is what
// says that one is the player's own.
//
// Unlike the bullets there is no velocity to read: what the player moves by comes out of the input
// the game processed that frame, in per character code. It is measured instead, the way the games
// after th13 measure their players: the position the game's own presentation showed is kept, and so
// is how far the player moved to reach it, and an extra presentation draws the player that same
// position moved t of that step further along - extrapolation, so the picture is ahead of the
// game's own frame rather than behind it. A step larger than 48px isn't a step: the player died,
// respawned or the stage changed, and 0 is used for the frame the measurement starts on.
// When the controls have changed, 0x4F9C30's integer speed table supplies the step.
//
// All three copies of the position are moved - a presentation that moved only one of them would
// leave whichever one the drawing reads behind - and all three are put back right after the render
// walk, so the game's own logic never sees a projected position.

static const size_t th20_player_position = 0x614;
static const size_t th20_player_copies[] = { 0x614, 0x5E4, 0x694 };
static const size_t th20_player_copies_count = 3;

struct Th20PlayerMotion {
	void* player;      // the player object this was measured from
	bool tracked;
	float position[3]; // where the game's own presentation showed it
	float delta[3];    // how far it moved to get there (the last game frame's step)
};
static Th20PlayerMotion th20_player_motion;
static float* th20_player_written[th20_player_copies_count];
static float th20_player_written_value[th20_player_copies_count][3];
static unsigned int th20_players_moved;
static float th20_player_movement; // the largest step seen since the last dump, in pixels
static unsigned int th20_options_live;
static void th20_options_measure();
static void th20_options_advance(float t);
static void th20_options_undo();

using Th20InputPoll = unsigned int(__fastcall*)(void*);
static char** const th20_input_manager = (char**)rebase(0x005B8898);
static void* const* const th20_input_states = (void* const*)rebase(0x005B889C);
static Th20InputPoll const th20_input_poll = (Th20InputPoll)rebase(0x00421B00);
static float* const th20_time_scale = (float*)rebase(0x005AEFE4);

// The player object, or null while there is none
static void* th20_player() {
	void* player = *(void**)(th20_side_table + 4);
	if (player == nullptr || !th20_readable((char*)player + th20_player_position, 12))
		return nullptr;
	return player;
}

// Measures where the player is and how far it moved, once per game frame, where the game has
// finished its own (in the present before the extra presentations run)
static void th20_player_measure() {
	Th20PlayerMotion& motion = th20_player_motion;
	void* player = th20_player();
	if (player == nullptr) {
		motion.tracked = false;
		return;
	}

	const float* position = (const float*)((char*)player + th20_player_position);
	float move_squared = 0.0f;
	for (int axis = 0; axis < 3; ++axis) {
		// A player that wasn't this object a frame ago has no step to project
		float delta = 0.0f;
		if (motion.tracked && motion.player == player) {
			delta = position[axis] - motion.position[axis];
			if (!(fabsf(delta) <= 48.0f))
				delta = 0.0f;
		}
		motion.delta[axis] = delta;
		motion.position[axis] = position[axis];
		move_squared += delta * delta;
	}
	// How far the player actually moved in the frame, not how far it moved along one axis: a step
	// that goes diagonally is the same speed as one that goes straight
	const float move = sqrtf(move_squared);
	if (move > th20_player_movement)
		th20_player_movement = move;
	motion.player = player;
	motion.tracked = true;
}

static int th20_input_index(const void* player) {
	char* manager = *th20_input_manager;
	if (manager == nullptr)
		return -1;
	const int selector = *(const int*)((const char*)player + 0x14854);
	const int count = *(const int*)(manager + 0x14);
	const int index = *(const int*)(manager + sizeof(int) * (2956 + selector));
	return index >= 0 && index < count && index < 4 ? index : -1;
}

static unsigned int th20_current_input(int index) {
	if (index < 0)
		return 0;
	void* state = th20_input_states[index];
	return state == nullptr ? 0 : *(const unsigned int*)((char*)state + 0x29C);
}

static unsigned int th20_fresh_input(int index) {
	char* manager = *th20_input_manager;
	if (manager == nullptr || index < 0)
		return 0;

	char* device = manager + 0x20 + (size_t)index * 0x3D4;
	// The poller records the active device in manager[6] as well as updating its own history.
	int* const selected = (int*)(manager + 0x18);
	const int saved_selected = *selected;
	const unsigned int input = PlayerInterpolation::PollWithoutState<0x3D4>(
		th20_input_poll, device, device);
	*selected = saved_selected;
	return input;
}

static PlayerInterpolation::Step th20_player_predicted_step(const Th20PlayerMotion& motion) {
	PlayerInterpolation::Step step = { 0.0f, 0.0f };
	const bool replay = *(const int*)rebase(0x005C6128) == replay_state &&
		*(const DWORD*)rebase(0x005C60FC) != 0;
	if (motion.player == nullptr || th20_bullets_held())
		return step;

	const int index = th20_input_index(motion.player);
	if (index < 0)
		return step;
	unsigned int fresh_input;
	if (replay) {
		const unsigned char* manager = *(unsigned char* const*)rebase(0x005C60FC);
		const int stage = manager == nullptr ? -1 : *(const int*)(manager + 0x258);
		const unsigned char* stage_data =
			manager != nullptr && stage >= 0 && stage < 8
				? manager + 0xE8 + stage * 0x2C
				: nullptr;
		const unsigned char* header = stage_data == nullptr
			? nullptr
			: *(const unsigned char* const*)(stage_data + 0x10);
		const unsigned short* next =
			stage_data == nullptr || header == nullptr ||
			*(const int*)(stage_data + 0x14) >= *(const int*)(header + 8)
				? nullptr
				: *(const unsigned short* const*)(stage_data + 4);
		if (next != nullptr)
			fresh_input = *next;
		else
			fresh_input = th20_current_input(index);
	} else {
		fresh_input = th20_fresh_input(index);
	}
	const PlayerInterpolation::Controls after =
		PlayerInterpolation::StandardControls(fresh_input, InputState::Focus);

	const char* player = (const char*)motion.player;
	step = PlayerInterpolation::FromSpeeds(after.direction, after.focus,
		*(const int*)(player + 0x20B4), *(const int*)(player + 0x20B8),
		*(const int*)(player + 0x20BC), *(const int*)(player + 0x20C0));
	const float scale = *(const float*)(player + 0x20EC) *
		*th20_time_scale / 128.0f;
	step.x *= scale;
	step.y *= scale;
	const float* position = (const float*)(player + th20_player_position);
	PlayerInterpolation::ClampStep(position[0], position[1], -184.0f, 184.0f, 32.0f, 432.0f,
		&step);
	return step;
}

// Moves the player t of the last frame's step ahead of where the game's presentation left it
static void th20_player_advance(float t) {
	for (size_t i = 0; i < th20_player_copies_count; ++i)
		th20_player_written[i] = nullptr;
	th20_players_moved = 0;

	const Th20PlayerMotion& motion = th20_player_motion;
	if (!motion.tracked || motion.player == nullptr || th20_bullets_held())
		return;

	const PlayerInterpolation::Step predicted = th20_player_predicted_step(motion);
	for (size_t i = 0; i < th20_player_copies_count; ++i) {
		float* position = (float*)((char*)motion.player + th20_player_copies[i]);
		if (!th20_readable(position, 12))
			continue;
		for (int axis = 0; axis < 3; ++axis) {
			th20_player_written_value[i][axis] = position[axis];
			const float delta = axis == 0 ? predicted.x : axis == 1 ? predicted.y : motion.delta[axis];
			position[axis] += delta * t;
		}
		th20_player_written[i] = position;
	}
	++th20_players_moved;
}

static void th20_player_undo() {
	for (size_t i = 0; i < th20_player_copies_count; ++i) {
		if (th20_player_written[i] == nullptr)
			continue;
		for (int axis = 0; axis < 3; ++axis)
			th20_player_written[i][axis] = th20_player_written_value[i][axis];
		th20_player_written[i] = nullptr;
	}
}

// ---------------------------------------------------------------------------
// Frame interpolation, stage 1: the player's own shots
// ---------------------------------------------------------------------------
//
// The shots live in a pool the player owns: 256 entries of 0x124 bytes starting at player+0x22B4.
// The player's own constructor says so - it calls FUN_004F4B80 on player+0x22B4 (0x4F4968), and
// that function clears the block's tail at +0x12580, which is exactly the
// player+0x22B4+0x12580 thprac's th20 module keeps its per character timers in. What makes the
// pool itself is FUN_004F41D0: FUN_0040BC20(pool, 0x124, 0x100, FUN_004F4CB0), a pool of 0x100
// (256) entries of 0x124 bytes, each handed to FUN_004F4CB0 to be initialized. The pool's per
// frame pass is FUN_00504950 (called on player+0x22B4 at 0x4F5383).
//
// An entry keeps its position at +0x50 (three floats) - the same offset the objects of this kind
// are drawn from: their drawing code hands obj+0x50 to FUN_0040BDA0 (which is `return this`) and
// copies the three floats it gets back into the sprite's drawn position at sprite+0x5BC
// (0x5046C2, 0x504B86 and 0x5059ED all do that). Those copies happen in whatever walk draws them,
// which is the one the extra presentations replay, so moving the entry's own position is all an
// extra presentation has to do - there is no second copy to chase.
//
// There is no velocity to read and no list to walk from here: the pool's entries are all in one
// array, and the state at slot+0x9C says whether a slot is in use. A slot that was free in the
// previous measurement has no step to project on its first active frame; otherwise a shot spawned
// while the player strafes would inherit the spawn offset as if it were its own motion. Anything
// past 48px is likewise treated as a replacement rather than a step.

static const size_t th20_shot_pool = 0x22B4;   // in the player: the first of 256 slots of 0x124
static const size_t th20_shot_slots = 0x100;
static const size_t th20_shot_stride = 0x124;
static const size_t th20_shot_position = 0x50; // in a slot: its position, 3 floats
static const size_t th20_shot_sprite_id = 0x18; // ...and the id of the sprite that draws it
static const size_t th20_shot_state = 0x9C;    // 1 is moving; 0 and 2 are not

// In the sprite (animation) manager: how to find a sprite by id, and where its drawn position is.
// The game looks a sprite up in FUN_0044CD00, whose array branch is reproduced here:
// sprite = [0x5C0028] + 0x710 + (id & 0xFFFF) * 0x600 (FUN_004494D0 is `this + n * 0x600`),
// the id it is for is at +0x4C0 (FUN_00449460 compares it), the in use byte is at +0x5F8, and the
// three floats the drawing puts on screen are at +0x5BC.
static const size_t th20_sprite_stride = 0x600;
static const size_t th20_sprite_base = 0x710;
static const size_t th20_sprite_in_use = 0x5F8;
static const size_t th20_sprite_id = 0x4C0;
static const size_t th20_sprite_position = 0x5BC;

static char* th20_sprite_for_id(unsigned int id) {
	char* manager = (char*)*th20_sprite_manager;
	if (manager == nullptr || id == 0 || (id & 0xFFFF) == 0xFFFF)
		return nullptr;
	char* sprite = manager + th20_sprite_base + (size_t)(id & 0xFFFF) * th20_sprite_stride;
	if (sprite[th20_sprite_in_use] == 0 || *(unsigned int*)(sprite + th20_sprite_id) != id)
		return nullptr;
	return sprite;
}

// The two option arrays the player owns: 10 and 12 slots of 0x12C bytes. A slot that is up keeps
// its two sprite ids at +0xDC/+0xE0; the update copies the position it is drawn at into those
// sprites, which is not replayed by an extra presentation. The position is measured on the
// sprites themselves, the same way the shots' sprites are.
static const size_t th20_option_arrays[2] = { 0x684, 0x123C };
static const size_t th20_option_counts[2] = { 10, 12 };
static const size_t th20_option_stride = 0x12C;
static const size_t th20_option_live = 0x00;
static const size_t th20_option_sprites = 0xDC;
static const size_t th20_option_slot_count = 10 + 12;

struct Th20OptionMotion {
	char* sprite;
	unsigned int id;
	bool tracked;
	float position[3];
	float delta[3];
};

static Th20OptionMotion th20_option_motion[th20_option_slot_count][2];
static float* th20_option_written[th20_option_slot_count][2];
static float th20_option_written_value[th20_option_slot_count][2][3];

static Th20OptionMotion* th20_option_motion_at(size_t slot, size_t sprite) {
	return &th20_option_motion[slot][sprite];
}

static size_t th20_option_slot_array(size_t slot) {
	return slot < th20_option_counts[0] ? 0 : 1;
}

static size_t th20_option_slot_index(size_t slot) {
	return slot < th20_option_counts[0] ? slot : slot - th20_option_counts[0];
}

static void th20_options_measure() {
	th20_options_live = 0;

	void* player = th20_player();
	for (size_t slot = 0; slot < th20_option_slot_count; ++slot) {
		const size_t array = th20_option_slot_array(slot);
		const size_t index = th20_option_slot_index(slot);
		const char* option = player == nullptr
			? nullptr
			: (const char*)player + th20_option_arrays[array] +
				index * th20_option_stride;
		const bool live = option != nullptr &&
			*(const int*)(option + th20_option_live) != 0;
		for (size_t sprite = 0; sprite < 2; ++sprite) {
			Th20OptionMotion& motion = *th20_option_motion_at(slot, sprite);
			const unsigned int id = live
				? *(const unsigned int*)(option + th20_option_sprites + sprite * 4)
				: 0;
			char* object = live ? th20_sprite_for_id(id) : nullptr;
			if (object == nullptr) {
				motion.tracked = false;
				motion.sprite = nullptr;
				motion.id = 0;
				continue;
			}

			const float* position = (const float*)(object + th20_sprite_position);
			for (int axis = 0; axis < 3; ++axis) {
				float delta = 0.0f;
				if (motion.tracked && motion.sprite == object && motion.id == id)
					delta = position[axis] - motion.position[axis];
				if (!(fabsf(delta) <= 48.0f))
					delta = 0.0f;
				motion.delta[axis] = delta;
				motion.position[axis] = position[axis];
			}
			motion.sprite = object;
			motion.id = id;
			motion.tracked = true;
		}
		if (live)
			++th20_options_live;
	}
}

static void th20_options_advance(float t) {
	if (th20_bullets_held())
		return;

	for (size_t slot = 0; slot < th20_option_slot_count; ++slot)
		for (size_t sprite = 0; sprite < 2; ++sprite)
			th20_option_written[slot][sprite] = nullptr;

	const bool enabled = Config::InterpolatePlayerBody != FALSE;
	for (size_t slot = 0; slot < th20_option_slot_count; ++slot) {
		for (size_t sprite = 0; sprite < 2; ++sprite) {
			const Th20OptionMotion& motion = *th20_option_motion_at(slot, sprite);
			if (!motion.tracked || motion.sprite == nullptr)
				continue;
			float* written = (float*)(motion.sprite + th20_sprite_position);
			for (int axis = 0; axis < 3; ++axis) {
				th20_option_written_value[slot][sprite][axis] = written[axis];
				if (enabled)
					written[axis] += motion.delta[axis] * t;
			}
			th20_option_written[slot][sprite] = written;
		}
	}
}

static void th20_options_undo() {
	for (size_t slot = 0; slot < th20_option_slot_count; ++slot) {
		for (size_t sprite = 0; sprite < 2; ++sprite) {
			float* written = th20_option_written[slot][sprite];
			if (written == nullptr)
				continue;
			for (int axis = 0; axis < 3; ++axis)
				written[axis] = th20_option_written_value[slot][sprite][axis];
			th20_option_written[slot][sprite] = nullptr;
		}
	}
}

struct Th20ShotMotion {
	void* player;
	bool tracked;
	bool live;
	unsigned int sprite_id;
	float position[3];
	float delta[3];
};
static Th20ShotMotion th20_shot_motion[th20_shot_slots];
static float* th20_shot_written[th20_shot_slots];
static float th20_shot_written_value[th20_shot_slots][3];
static float* th20_shot_sprite_written[th20_shot_slots];
static float th20_shot_sprite_written_value[th20_shot_slots][3];
static unsigned int th20_shots_in_play;
static unsigned int th20_shots_moved;
static unsigned int th20_shots_with_sprite;
static unsigned int th20_shots_without_sprite;

static float* th20_shot_position_at(char* player, size_t slot) {
	return (float*)(player + th20_shot_pool + th20_shot_stride * slot + th20_shot_position);
}

// Measures where each shot is and how far it moved, once per game frame (see th20_player_measure)
static void th20_shots_measure() {
	th20_shots_in_play = 0;
	char* player = (char*)th20_player();
	for (size_t slot = 0; slot < th20_shot_slots; ++slot) {
		Th20ShotMotion& motion = th20_shot_motion[slot];
		char* object = player != nullptr
			? player + th20_shot_pool + th20_shot_stride * slot
			: nullptr;
		const float* position = object != nullptr ? th20_shot_position_at(player, slot) : nullptr;
		const int state = object != nullptr ? *(const int*)(object + th20_shot_state) : 0;
		const unsigned int sprite_id =
			object != nullptr ? *(const unsigned int*)(object + th20_shot_sprite_id) : 0;
		if (position == nullptr || state != 1) {
			motion.tracked = false;
			motion.live = false;
			continue;
		}

		for (int axis = 0; axis < 3; ++axis) {
			float delta = 0.0f;
			if (motion.tracked && motion.live && motion.player == player &&
				motion.sprite_id == sprite_id) {
				delta = position[axis] - motion.position[axis];
				if (!(fabsf(delta) <= 48.0f))
					delta = 0.0f;
			}
			motion.delta[axis] = delta;
			motion.position[axis] = position[axis];
		}
		motion.player = player;
		motion.tracked = true;
		motion.live = true;
		motion.sprite_id = sprite_id;
		++th20_shots_in_play;
	}
}

static void th20_shots_advance(float t) {
	for (size_t slot = 0; slot < th20_shot_slots; ++slot) {
		th20_shot_written[slot] = nullptr;
		th20_shot_sprite_written[slot] = nullptr;
	}
	th20_shots_moved = 0;
	th20_shots_with_sprite = 0;
	th20_shots_without_sprite = 0;

	if (th20_bullets_held())
		return;

	for (size_t slot = 0; slot < th20_shot_slots; ++slot) {
		const Th20ShotMotion& motion = th20_shot_motion[slot];
		if (!motion.tracked || !motion.live || motion.player == nullptr)
			continue;
		if (motion.delta[0] == 0.0f && motion.delta[1] == 0.0f && motion.delta[2] == 0.0f)
			continue;
		float* position = th20_shot_position_at((char*)motion.player, slot);
		if (position == nullptr)
			continue;
		for (int axis = 0; axis < 3; ++axis) {
			th20_shot_written_value[slot][axis] = position[axis];
			position[axis] += motion.delta[axis] * t;
		}
		th20_shot_written[slot] = position;
		++th20_shots_moved;

		// The sprite the shot is drawn through keeps its own copy of the position, and the game
		// writes it while it updates the shot - which the extra presentations don't replay, so it
		// has to be moved here as well (see th20_sprite_for_id and the comment above)
		const size_t offset = th20_shot_pool + th20_shot_stride * slot;
		const unsigned int id = *(const unsigned int*)((char*)motion.player + offset + th20_shot_sprite_id);
		char* sprite = th20_sprite_for_id(id);
		if (sprite == nullptr) {
			++th20_shots_without_sprite;
			continue;
		}
		float* drawn = (float*)(sprite + th20_sprite_position);
		for (int axis = 0; axis < 3; ++axis) {
			th20_shot_sprite_written_value[slot][axis] = drawn[axis];
			drawn[axis] = position[axis];
		}
		th20_shot_sprite_written[slot] = drawn;
		++th20_shots_with_sprite;
	}
}

static void th20_shots_undo() {
	for (size_t slot = 0; slot < th20_shot_slots; ++slot) {
		float* position = th20_shot_written[slot];
		if (position != nullptr) {
			for (int axis = 0; axis < 3; ++axis)
				position[axis] = th20_shot_written_value[slot][axis];
			th20_shot_written[slot] = nullptr;
		}
		float* drawn = th20_shot_sprite_written[slot];
		if (drawn != nullptr) {
			for (int axis = 0; axis < 3; ++axis)
				drawn[axis] = th20_shot_sprite_written_value[slot][axis];
			th20_shot_sprite_written[slot] = nullptr;
		}
	}
}

// ---------------------------------------------------------------------------
// Frame interpolation: the menus' text
// ---------------------------------------------------------------------------
//
// th20's text manager is an AsciiInf, the same class th19 has (its RTTI name is at 0x5B45D8 and
// its constructor FUN_0046C080, which picks ascii.anm, ascii_960.anm or ascii1280.anm by the
// resolution). Drawing a string appends a record: the records are a flat array at manager+0x11BC,
// 0x140 bytes each (FUN_0046B7F0 moves them around with 0x140 and the appends FUN_0046CA40 and
// FUN_0046CE90 write at `manager + 0x11BC + count * 0x140`), the count is at manager+0x1A1BC and
// the append refuses to add any past 0x140 of them (0x46CA4C `cmp [eax+1A1BCh], 140h`). How long a
// record lives is at record+0x134, aged every frame by the manager's update task (id 8,
// FUN_00470300 -> FUN_0046B7F0, which drops what ran out and compacts the rest).
//
// The appends happen while the frame is being drawn, so an extra presentation that draws the same
// screen appends its own records after the ones the game's own pass left behind and draws both -
// the same text twice, which these screens' alpha blending turns into text that looks a little
// denser than the game's own frame shows, or, where the second batch lands somewhere else, into a
// second copy of it.
//
// The count is put back to what the game's own pass started from before every extra presentation:
// each one then appends its own records from the start of the array, exactly the way the game's own
// frame did, and what it leaves behind is what the game's own pass left - so both have to come out
// the same, which is what the diagnostics below count. The aging is the other half of it, and that
// happens in the update pass, which the extra presentations don't replay.
//
// Where the manager lives is the one thing th19 could read out of a global and th20 cannot: this
// game builds it on its loading thread (FUN_00471060 makes the object and calls the constructor at
// 0x471084, and nothing stores the result - the loader only tests it), so it is caught where it is
// constructed instead, by taking over that one call.
static auto th20_text_constructor = (int(__fastcall*)(void*))rebase(0x0046C080);

static int __fastcall th20_text_constructor_hook(void* text) {
	th20_text_object = text;
	return th20_text_constructor(text);
}

static unsigned int th20_text_count() {
	if (th20_text_object == nullptr ||
		!th20_readable((char*)th20_text_object + th20_text_record_count, 4))
		return 0;
	return *(unsigned int*)((char*)th20_text_object + th20_text_record_count);
}

static void th20_text_records_save() {
	th20_text_records = th20_text_count();
}

static void th20_text_records_restore() {
	if (th20_text_object != nullptr &&
		th20_readable((char*)th20_text_object + th20_text_record_count, 4))
		*(unsigned int*)((char*)th20_text_object + th20_text_record_count) = th20_text_records;
}

// ---------------------------------------------------------------------------
// Frame interpolation, stage 1: the straight lasers
// ---------------------------------------------------------------------------
//
// The lasers live in a manager of their own, in the side table's +0x14 (the same slot th19 keeps
// its laser manager in): the manager's constructor is FUN_004D3CA0, which the side record stores
// through FUN_0041DE50 - `*(record + 0x14) = manager`. That constructor loads bullet.anm into
// +0x48, registers the update task FUN_004D5B10 as 0x25 and the draw task FUN_004D5BB0 as 0x27,
// and makes the list its lasers go on at +0x10 (FUN_0044A640(manager + 0x10, 0)); the object
// itself is the 0x58 bytes FUN_004C80E0 allocates.
//
// The individual lasers are made by FUN_004D47F0(manager, kind, parameters), whose kinds are 0
// LaserLineInf, 1 LaserInfiniteInf, 2 LaserBeamInf and 3 LaserCurveInf (the four debug strings in
// laser.cpp name them, one per case). It refuses to add any past 0x200 (the count at manager+0x28),
// numbers them from 0x10000 up (manager+0x2C, written into the object at +0x8C), calls the object's
// Init through its vtable's +0x14 and then threads it onto the list with FUN_004C9300, which is
//
//   FUN_0044A670(object + 8, object);          the node lives inside the object, at +8
//   FUN_0044A6B0(manager + 0x10, object + 8);  ...and is what goes on the list
//   ++manager[0x28];
//
// A node is {object, next} - FUN_0044A670 writes the object at +0 and zeroes +4 - and FUN_0040FF90
// is `*(this + 4)`, which is the field both the game's own walks and this one follow. So the list
// is walked from the newest node at manager+0x14 by following node+4 until there is none, taking
// the object from node+0, with the manager's own count at +0x28 as the bound. That is the same
// shape th19's lasers have, and it is what the game's own draw walk FUN_004D00C0 does (it begins
// the list at manager+0x10 and lets each object draw itself through vtable+0x20).
//
// Where a laser is and which way it points is read out of it where the picture is drawn, in the
// render walk the extra presentations replay, so writing those fields is all an extra presentation
// has to do - the same as the player, and unlike the shots. Both of the straight kinds draw from
// the same fields: their draw functions (FUN_004D0290 for LaserLineInf, FUN_004D01D0 for
// LaserInfiniteInf, both reached through vtable+0x20) set their animation's position from object+0x58
// and its angle from object+0x70, and the line kind asks FUN_004D6BD0 for its far end, which is
// `position + (cos, sin) * object+0x74` - so the position is at +0x58, the angle at +0x70 and the
// length at +0x74. The kind that draws nothing but a beam and the curve one are left alone: the
// beam's own update is a stub (it is not moved at all), and the curve one is not a straight line.
//
// How they move is measured rather than read, for the reason the player's and the shots' motion is:
// the kinds do not share the fields they are moved by, and the line kind grows its length before it
// moves. What the game's own last frame did to the three drawn fields is what an extra presentation
// projects forward, which is true of both kinds without knowing either one's movement.

static const size_t th20_laser_manager = 0x14;         // in a side record
static const size_t th20_laser_newest = 0x14;          // in the manager: the newest node of the list
static const size_t th20_laser_manager_count = 0x28;   // ...and how many are on it

// In a node: the object it holds and the node before it. In an object: the state the draw walk
// leaves out, and the three fields the picture is drawn from
static const size_t th20_laser_node_object = 0x0;
static const size_t th20_laser_node_next = 0x4;
static const size_t th20_laser_state = 0x20;
static const size_t th20_laser_position = 0x58;
static const size_t th20_laser_angle = 0x70;
static const size_t th20_laser_length = 0x74;
static const size_t th20_laser_id = 0x8C;
static const unsigned int th20_laser_max = 0x200;      // the cap the maker checks

// How far one game frame can move a laser before it is not a step any more but a laser that was
// replaced or whose picture jumped: a laser moves a few pixels a frame at most, turns far slower
// than a radian a frame, and grows by less than its own length at once
static const float th20_laser_step_max = 48.0f;
static const float th20_laser_turn_max = 1.0f;
static const float th20_laser_growth_max = 256.0f;

// Whether an object is one of the two kinds this projects, by its vtable (read out of the two
// constructors: FUN_004C88E0 writes 0x571148 into a LaserLineInf, FUN_004C8880 0x5712E8 into a
// LaserInfiniteInf)
static bool th20_laser_straight(const void* object) {
	if (object == nullptr)
		return false;
	const DWORD vtable = *(const DWORD*)object;
	return vtable == rebase(0x00571148) || vtable == rebase(0x005712E8);
}

// One entry per laser in play: where the game's own presentation showed it and how far the game's
// own frame moved it
static const size_t th20_lasers_max = th20_laser_max * 2;
struct Th20LaserMotion {
	void* object;      // the laser this was measured from
	unsigned int id;   // ...and the id it had, so an address reused by a new laser is told apart
	bool seen;         // whether the measurement being made found it again
	bool written;      // whether the presentation being drawn moved it
	float position[3]; // where the game's own presentation showed it
	float angle;
	float length;
	float delta[3];    // the step the last game frame moved it by
	float angle_delta;
	float length_delta;
};
static Th20LaserMotion th20_laser_motion[th20_lasers_max];
static size_t th20_laser_motions;

// What the last measurement and the last presentation saw, for the diagnostics
static unsigned int th20_lasers_in_play;
static unsigned int th20_lasers_managers_say;
static unsigned int th20_lasers_projected;
static unsigned int th20_lasers_line;
static unsigned int th20_lasers_infinite;

// The manager a side record holds, if it looks like the one this was written for: its count is
// within the cap the maker checks, and the fields around the list are readable
static char* th20_laser_manager_at(size_t side) {
	char* manager = *(char**)(th20_side_table + th20_side_stride * side + th20_laser_manager);
	if (manager == nullptr)
		return nullptr;
	if (!th20_readable(manager + th20_laser_manager_count, 4) ||
		!th20_readable(manager + th20_laser_newest, 4))
		return nullptr;
	if (*(unsigned int*)(manager + th20_laser_manager_count) > th20_laser_max)
		return nullptr;
	return manager;
}

// Measures one laser: what the game's own frame did to the fields the picture is drawn from. The
// first frame a laser is seen in has no step to project, so it starts at 0.
static void th20_laser_track(void* object) {
	const unsigned int id = *(const unsigned int*)((char*)object + th20_laser_id);

	Th20LaserMotion* motion = nullptr;
	for (size_t i = 0; i < th20_laser_motions; ++i) {
		if (th20_laser_motion[i].object == object && th20_laser_motion[i].id == id) {
			motion = &th20_laser_motion[i];
			break;
		}
	}
	const bool fresh = motion == nullptr;
	if (fresh) {
		if (th20_laser_motions >= th20_lasers_max)
			return;
		motion = &th20_laser_motion[th20_laser_motions++];
		motion->object = object;
		motion->id = id;
		motion->written = false;
	}
	motion->seen = true;

	const float* position = (const float*)((char*)object + th20_laser_position);
	const float angle = *(const float*)((char*)object + th20_laser_angle);
	const float length = *(const float*)((char*)object + th20_laser_length);

	for (int axis = 0; axis < 3; ++axis) {
		float delta = fresh ? 0.0f : position[axis] - motion->position[axis];
		if (!(fabsf(delta) <= th20_laser_step_max))
			delta = 0.0f;
		motion->delta[axis] = delta;
		motion->position[axis] = position[axis];
	}
	float angle_delta = fresh ? 0.0f : angle - motion->angle;
	if (!(fabsf(angle_delta) <= th20_laser_turn_max))
		angle_delta = 0.0f;
	motion->angle_delta = angle_delta;
	motion->angle = angle;
	float length_delta = fresh ? 0.0f : length - motion->length;
	if (!(fabsf(length_delta) <= th20_laser_growth_max))
		length_delta = 0.0f;
	motion->length_delta = length_delta;
	motion->length = length;
}

// Measures every laser the game has in play, once per game frame, where the game has finished its
// own (in the present before the extra presentations run, next to the player's own measuring)
static void th20_lasers_measure() {
	th20_lasers_in_play = 0;
	th20_lasers_managers_say = 0;
	for (size_t i = 0; i < th20_laser_motions; ++i)
		th20_laser_motion[i].seen = false;

	// A picture the game is not updating is not moving its lasers either, so there is no step to
	// measure for it (the same flags the game's own laser tasks stop for)
	if (th20_bullets_held())
		return;

	for (size_t side = 0; side < th20_side_max; ++side) {
		char* manager = th20_laser_manager_at(side);
		if (manager == nullptr)
			continue;

		// The manager's own count is what the game keeps up to date as lasers are made and
		// released, so it is the bound this walk uses; the slack is only so a count that was off by
		// a frame can't hide a laser
		const unsigned int count = *(unsigned int*)(manager + th20_laser_manager_count);
		th20_lasers_managers_say += count;

		void* node = *(void**)(manager + th20_laser_newest);
		for (unsigned int guard = 0; node != nullptr && guard < count + 8 && guard < th20_lasers_max;
			++guard) {
			void* object = *(void**)((char*)node + th20_laser_node_object);
			void* next = *(void**)((char*)node + th20_laser_node_next);

			// The draw walk leaves out a laser whose state says so, so there is nothing on screen
			// to project for it
			if (th20_laser_straight(object) &&
				*(const int*)((char*)object + th20_laser_state) != 1) {
				++th20_lasers_in_play;
				th20_laser_track(object);
			}
			node = next;
		}
	}

	// Lasers that are gone keep no entry, so the list holds this frame's lasers and only them
	size_t kept = 0;
	for (size_t i = 0; i < th20_laser_motions; ++i) {
		if (!th20_laser_motion[i].seen)
			continue;
		if (kept != i)
			th20_laser_motion[kept] = th20_laser_motion[i];
		++kept;
	}
	th20_laser_motions = kept;
}

// Moves every laser t of the last game frame's step ahead of where the game's own presentation left
// it. What is written is what the drawing reads, and the values it writes over are the ones
// measured, so th20_lasers_undo can put them back out of the same entries.
static void th20_lasers_advance(float t) {
	th20_lasers_projected = 0;
	th20_lasers_line = 0;
	th20_lasers_infinite = 0;
	if (th20_bullets_held())
		return;

	for (size_t i = 0; i < th20_laser_motions; ++i) {
		Th20LaserMotion& motion = th20_laser_motion[i];
		motion.written = false;
		if (!th20_laser_straight(motion.object))
			continue;

		float* position = (float*)((char*)motion.object + th20_laser_position);
		for (int axis = 0; axis < 3; ++axis)
			position[axis] = motion.position[axis] + motion.delta[axis] * t;
		*(float*)((char*)motion.object + th20_laser_angle) = motion.angle + motion.angle_delta * t;
		// A length the drawing read as negative would point the beam backwards, so it never is one
		const float length = motion.length + motion.length_delta * t;
		*(float*)((char*)motion.object + th20_laser_length) = length > 0.0f ? length : 0.0f;

		motion.written = true;
		++th20_lasers_projected;
		if (*(const DWORD*)motion.object == rebase(0x00571148))
			++th20_lasers_line;
		else
			++th20_lasers_infinite;
	}
}

// Puts the lasers back, so the game's own logic sees the state it left behind and not the projected
// one.
static void th20_lasers_undo() {
	for (size_t i = 0; i < th20_laser_motions; ++i) {
		Th20LaserMotion& motion = th20_laser_motion[i];
		if (!motion.written)
			continue;
		motion.written = false;
		if (!th20_laser_straight(motion.object))
			continue;

		float* position = (float*)((char*)motion.object + th20_laser_position);
		for (int axis = 0; axis < 3; ++axis)
			position[axis] = motion.position[axis];
		*(float*)((char*)motion.object + th20_laser_angle) = motion.angle;
		*(float*)((char*)motion.object + th20_laser_length) = motion.length;
	}
}

// What the frame's presentations left the text list at. The game's own pass is what it is supposed
// to end at (see the menus' text above), so a bigger number than that is the extra presentations
// having appended on top of the game's records instead of in their place, which is the text being
// drawn twice.
static void th20_text_records_end_check() {
	th20_text_records_end = th20_text_count();
}

// Moves every bullet in play forward by t frames (t = 0 is the state the game is in) and remembers
// what it changed, so th20_bullets_undo can put it back.
static void th20_bullets_advance(float t) {
	th20_saved_bullets_count = 0;
	th20_bullets_in_play = 0;
	th20_bullets_moved = 0;

	// The managers are made when a game starts and the table is rebuilt with it, so which records
	// hold one is looked up every frame rather than once (eight pointer reads)
	th20_bullet_find_managers();
	if (th20_bullets_held())
		return;

	unsigned int frames_per_render = *th20_frames_per_render;
	if (frames_per_render > 2) // the game's own setting only goes to 2
		frames_per_render = 2;

	for (size_t side = 0; side < th20_bullet_manager_count; ++side) {
		char* manager = th20_bullet_managers[side];
		if (manager == nullptr)
			continue;

		for (size_t layer = 0; layer < th20_bullet_layers; ++layer) {
			void* bullet = *(void**)(manager + th20_bullet_layer_head + layer * 4);
			// The list is the game's own and this runs where nothing can change it; the bound is
			// only so a list that got broken some other way can't run away with the frame
			for (size_t guard = 0; bullet != nullptr && guard < th20_bullets_saved_max * 4; ++guard) {
				void* next = *(void**)((char*)bullet + th20_bullet_layer_next);
				const unsigned int flags = *(const unsigned int*)((char*)bullet + th20_bullet_flags);
				// A held bullet is neither moved nor drawn, so there is nothing to project for it
				if ((flags & 0x200) == 0) {
					++th20_bullets_in_play;
					if (th20_saved_bullets_count < th20_bullets_saved_max) {
						const float step = t * (float)(frames_per_render + 1) * th20_bullet_step_scale(bullet);
						float* position = (float*)((char*)bullet + th20_bullet_position);
						const float* velocity = (const float*)((char*)bullet + th20_bullet_velocity);
						Th20SavedBullet& saved = th20_saved_bullets[th20_saved_bullets_count++];
						saved.position = position;
						for (int axis = 0; axis < 3; ++axis) {
							saved.position_value[axis] = position[axis];
							position[axis] += velocity[axis] * step;
						}
						++th20_bullets_moved;
					}
				}
				bullet = next;
			}
		}
	}
}

// Puts the positions back, so the game's own logic sees the state it left behind and not the
// projected one.
static void th20_bullets_undo() {
	for (size_t i = 0; i < th20_saved_bullets_count; ++i) {
		const Th20SavedBullet& saved = th20_saved_bullets[i];
		for (int axis = 0; axis < 3; ++axis)
			saved.position[axis] = saved.position_value[axis];
	}
	th20_saved_bullets_count = 0;
}

// Which of the side table's records hold a bullet manager, and how many bullets they say they
// walked (a second opinion on the walk, for the diagnostics)
static void th20_bullet_find_managers() {
	th20_bullet_manager_count = 0;
	th20_bullets_managers_say = 0;
	for (size_t side = 0; side < th20_side_max; ++side) {
		char* manager = th20_bullet_manager(side);
		if (manager == nullptr)
			continue;
		th20_bullet_managers[th20_bullet_manager_count++] = manager;
		th20_bullets_managers_say += *(unsigned int*)(manager + th20_bullet_count);
	}
}

// Diagnostics: press U to write the presentation timing of the last frames to oilp_diag.txt
static const unsigned int th20_diag_frames_max = 300;
static const unsigned int th20_diag_presents_max = 8;
struct Th20DiagFrame {
	LARGE_INTEGER base;                                 // the game's own present of the frame
	unsigned int presents;
	LARGE_INTEGER present_time[th20_diag_presents_max]; // when each presentation happened
};
static Th20DiagFrame th20_diag_frames[th20_diag_frames_max];
static unsigned int th20_diag_count;

static LARGE_INTEGER th20_perf_freq;

// How many of the render calls and presents were taken over, for the diagnostics (the patch's own
// console messages don't reach the user with the debug console off, and this is what says whether
// the patterns still matched)
static unsigned int th20_render_patched;
static const unsigned int th20_render_sites = 3;
static unsigned int th20_present_patched;
static const unsigned int th20_present_sites = 3;

void th20_diag_dump() {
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

	unsigned int count = th20_diag_count < th20_diag_frames_max ? th20_diag_count : th20_diag_frames_max;
	unsigned int start = th20_diag_count < th20_diag_frames_max ? 0 : th20_diag_count % th20_diag_frames_max;

	fprintf(file, "oilp frame interpolation diagnostics\n");
	fprintf(file, "logic frame rate: %.2f, configured presentation rate: %.2f\n",
		Limiter::game_fps, Limiter::PresentRate());
	// The game hands its frame pacing to the limiter from the wait it would sleep in (see
	// th20_frame_wait), and that only happens while its own clock still says the next frame is
	// ahead of it - which it does not while the game presents with vsync on and the display is
	// what paces it. The input latency setting is what decides between the two: 0x41C535 reads it
	// and picks D3DPRESENT_INTERVAL_IMMEDIATE (0x80000000) only for the fastest setting, 3.
	fprintf(file, "input latency setting: %u (the fastest is 3), limiter ticked: %s\n",
		*(unsigned char*)rebase(0x005C4F89), th20_limiter_ticked ? "yes" : "no");
	fprintf(file, "configured game frame rate: %u, current limiter target: %.2f\n",
		Config::GameFPS, Limiter::game_fps);
	fprintf(file, "taken over: %u of %u render call(s), %u of %u present call(s)\n",
		th20_render_patched, th20_render_sites, th20_present_patched, th20_present_sites);
	fprintf(file, "anm layer index: %u of 2 selection walk(s), %u rebuild(s), "
		"primary %u, secondary %u, overflow: %s\n",
		th20_anm_index_patched, th20_anm_index_rebuilds,
		th20_anm_primary_count, th20_anm_secondary_count,
		th20_anm_index_overflow ? "yes" : "no");
	fprintf(file, "frames recorded: %u\n", count);
	// The bullets (see th20_bullets_advance). The last line counts them from the other side - out
	// of each manager's own counter rather than by walking its chains - so a walk that stopped
	// finding bullets would say so right here: the only difference the two can have is a bullet
	// the draw walk itself leaves out, which is not on screen to project for
	fprintf(file, "bullets: %u in play, %u projected forward (last presentation)\n",
		th20_bullets_in_play, th20_bullets_moved);
	fprintf(file, "bullets: the managers' own count says %u, %u manager(s) found\n",
		th20_bullets_managers_say, (unsigned int)th20_bullet_manager_count);
	// The player (see th20_player_measure): what the last presentation moved, and how far the step
	// it projects from was
	fprintf(file, "player: %u moved, up to %.2f px a frame since the last dump\n",
		th20_players_moved, th20_player_movement);
	th20_player_movement = 0.0f;
	// The player's own shots (see th20_shots_measure): 256 slots, of which the ones in play are the
	// ones that moved
	fprintf(file, "shots: %u in play, %u projected (last presentation)\n",
		th20_shots_in_play, th20_shots_moved);
	fprintf(file, "shots: %u of the projected had the sprite that draws them (%u without)\n",
		th20_shots_with_sprite, th20_shots_without_sprite);
	// The lasers (see th20_lasers_measure). The last line counts the same objects from the other
	// side - out of each manager's own counter rather than by walking its list - so a walk that
	// stopped finding lasers would say so right here: the only difference the two can have is a
	// laser the draw walk itself leaves out, which is not on screen to project for
	fprintf(file, "lasers: %u in play, %u projected forward, %u line and %u endless\n",
		th20_lasers_in_play, th20_lasers_projected, th20_lasers_line, th20_lasers_infinite);
	fprintf(file, "lasers: the managers' own count says %u\n", th20_lasers_managers_say);
	// The menus' text (see the menus' text above): what the array held when the game's own pass of
	// the render walk started, what that pass left behind, and what the whole frame left behind. The
	// last two are the same when the extra presentations put their records where the game's own pass
	// put its own (which is the point of putting the count back); the third being the bigger one is
	// them appending on top of the game's records, which draws the same text twice.
	fprintf(file, "text: %u record(s) at the game's own pass, %u after it, %u at the end of the frame\n",
		th20_text_records, th20_text_records_after, th20_text_records_end);

	double presents = 0.0;
	double first = 0.0;
	double last = 0.0;
	for (unsigned int i = 0; i < count; ++i) {
		const Th20DiagFrame& frame = th20_diag_frames[(start + i) % th20_diag_frames_max];
		fprintf(file, "frame %4u: %u present(s)", i, frame.presents);
		for (unsigned int p = 0; p < frame.presents && p < th20_diag_presents_max; ++p)
			fprintf(file, " [%u] %.2fms", p,
				(double)(frame.present_time[p].QuadPart - frame.base.QuadPart) * 1000.0 / (double)th20_perf_freq.QuadPart);
		fprintf(file, "\n");
		presents += frame.presents;
		if (i == 0)
			first = (double)frame.base.QuadPart;
		last = (double)frame.base.QuadPart;
	}
	if (last > first)
		fprintf(file, "average: %.3f presents per frame, %.1f presentations per second\n",
			presents / (double)count, presents * (double)th20_perf_freq.QuadPart / (last - first));

	fclose(file);
	printf("Wrote oilp_diag.txt\n");
}

// One extra presentation of the frame: the render block the game runs, once more, so the state the
// game is in is drawn and presented again. The game's own presentation is the first one of a frame
// and the extras are spread over the rest of it, right where the game would otherwise sit and wait
// for the next one, so they land on the display's refresh evenly.
//
// t is where this presentation sits between the game's own one and the next one, i.e. how far the
// objects it draws are moved forward; t = 0 is the state the game's own presentation showed.
static void th20_extra_presentation(float t) {
	IDirect3DDevice9* device = th20_device();
	if (device == nullptr)
		return;

	device->BeginScene();
	// Put back whatever the scene was drawn with (see th20_render_hook)
	if (th20_scene_transforms) {
		device->SetTransform(D3DTS_VIEW, &th20_scene_view);
		device->SetTransform(D3DTS_PROJECTION, &th20_scene_projection);
	}
	if (th20_scene_viewport.Width != 0)
		device->SetViewport(&th20_scene_viewport);

	// The block itself, in the order the game runs it
	th20_reset_sprite_queue(*th20_sprite_manager);
	*th20_render_flag = 0xFF;
	th20_flush_sprite_queue(th20_renderer);

	// The reset above emptied the queue, exactly the way the game's own block empties it right
	// before it draws the objects into it - so the objects are drawn again here to fill it
	ToolState::ReadyToDraw();
	if (Config::InterpolateBulletsAndLasers) {
		th20_bullets_advance(t);
	}
	if (Config::InterpolatePlayerBody) {
		th20_player_advance(t);
		th20_options_advance(t);
	}
	if (Config::InterpolatePlayerShots) {
		th20_shots_advance(t);
	}
	if (Config::InterpolateBulletsAndLasers) {
		th20_lasers_advance(t);
	}
	InterpolationDiag::Report(
		Config::InterpolatePlayerBody ? th20_players_moved : 0u,
		Config::InterpolatePlayerBody ? th20_options_live : 0u,
		Config::InterpolatePlayerShots ? th20_shots_in_play : 0u,
		Config::InterpolateBulletsAndLasers ? th20_bullets_moved : 0u,
		Config::InterpolateBulletsAndLasers ? th20_lasers_projected : 0u);
	// The text list goes back to how the game's own pass of the walk found it, so this
	// presentation appends its records where that pass put its own and draws the same text it drew
	th20_text_records_restore();
	// The stage's draw callbacks advance its transition (see th20_stage_save); put the object back
	// afterwards so an extra pass cannot move the transition a second or third time
	th20_stage_save();
	th20_in_extra = true;
	// Put the shake back around this pass, so it draws the same offset the game's own pass did (see
	// the screen shake comment above)
	if (th20_shake_fields_ok) {
		extra_float_state_begin(&th20_shake_back);
		extra_float_state_begin(&th20_shake_front);
	}
	th20_anm_mark_layers_dirty();
	th20_render_objects(*th20_scene);
	if (th20_shake_fields_ok) {
		extra_float_state_end(&th20_shake_front);
		extra_float_state_end(&th20_shake_back);
	}
	th20_in_extra = false;
	th20_stage_restore();
	th20_lasers_undo();
	th20_shots_undo();
	th20_options_undo();
	th20_player_undo();
	th20_bullets_undo();
	th20_draw_sprite_queue(*th20_sprite_manager);

	device->SetTexture(0, nullptr);
	device->EndScene();

	// The extras are presented with the device's own Present, without the hooks the tools put in
	// front of it (see d3d9_present_bypassing_hooks) - unless the patch didn't hook D3D9 at all,
	// and then there is only the device's own Present to use
	if (d3d9_hooked_device() != nullptr)
		d3d9_present_bypassing_hooks();
	else
		d3d9_present_frame(device);
	overlay_mark_presentation();
}

// Presents the frame the game just drew, and then the extra presentations the config asked for.
// This is what the game's own present call runs instead of: the call is replaced with a call to
// this, and the present the game sets up after it (loading the device, pushing the arguments and
// calling it) is skipped over, so the game ends up right after its own present call again, with
// the result in eax where its code expects it.
static HRESULT th20_present_hook() {
	IDirect3DDevice9* device = th20_device();
	if (device == nullptr)
		return E_FAIL;

	// Where the player is and how far it moved - once per game frame, where the game's own work for
	// it has finished (see th20_player_measure)
	th20_player_measure();
	th20_shots_measure();
	th20_options_measure();
	th20_lasers_measure();

	static bool freq_queried = false;
	if (!freq_queried) {
		freq_queried = true;
		QueryPerformanceFrequency(&th20_perf_freq);
	}

	// A high replay fast-forward rate can leave the game's clock far enough behind that its own
	// wait never reaches TickUntil(), so refresh the target here as well. This also notices when
	// the replay fast-forward or slow-down key is released without requiring another FPS change.
	Limiter::PollTargetFPS();

	// The frame rate this game runs at, and the pacing that goes with it, are the game's own: it
	// presents with vsync off (and paces itself through the limiter) only while its input latency
	// setting is the fastest one. Any other setting has it present with vsync on, and then the
	// presents throttle everything - including the extra presentations, which would be waiting for
	// the display each time - so the game would visibly slow down instead of getting smoother.
	static bool pacing_checked = false;
	if (!pacing_checked) {
		pacing_checked = true;
		unsigned char latency = *(unsigned char*)rebase(0x005C4F89);
		if (!th20_limiter_ticked || latency != 3) {
			printf("th20 is presenting with vsync (input latency setting %u, limiter ticked: %s):\n"
				"set the game's input latency setting to the fastest one, or the frame interpolation has no pacing to follow!\n",
				latency, th20_limiter_ticked ? "yes" : "no");
		}
	}

	LARGE_INTEGER base;
	QueryPerformanceCounter(&base);

	// Where the game's own part of this frame started, so the extras can tell whether they still
	// fit before the next frame is due. The limiter's own FrameWork() can't be used here: th20 is
	// paced through TickUntil, which doesn't have the game report where its frame ended, so it
	// would count the previous frame's extra presentations as this frame's work and drop them.
	LARGE_INTEGER frame_start = Limiter::FrameStart();
	LARGE_INTEGER game_work;
	game_work.QuadPart = base.QuadPart - frame_start.QuadPart;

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
	LARGE_INTEGER present_time[th20_diag_presents_max];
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
		// fraction is carried over to the next frame, so a rate that isn't a multiple of the
		// game's frame rate still averages out ("*144" with 60fps logic presents 2 and 3
		// alternately).
		// How many presentations this frame gets, and how far apart they sit: the limiter works
		// both out (see Limiter::ExtraPresentations), carrying a rate that is not a multiple of
		// the game's frame rate over from frame to frame, so every game behaves the same way here
		LARGE_INTEGER spacing;
		unsigned int extras = Limiter::ExtraPresentations(rate, spacing);
		LARGE_INTEGER frame_wait = Limiter::FrameWait();
		if (extras > 0 && spacing.QuadPart > 0) {
			// The presentations can't run past the end of the frame either - the game's own
			// clock is what decides when the next frame is due, and a frame that overruns it
			// makes the game's catch up run twice. An extra presentation costs about as much
			// as the game's own pass did, so if the last ones wouldn't fit before the next
			// frame starts they're dropped (the frame is then presented fewer times, but
			// never late).
			bool has_deadline = frame_start.QuadPart > 0 && game_work.QuadPart > 0;
			LARGE_INTEGER deadline;
			deadline.QuadPart = frame_start.QuadPart + frame_wait.QuadPart;

			for (unsigned int k = 1; k <= extras; ++k) {
				LARGE_INTEGER target;
				target.QuadPart = base.QuadPart + spacing.QuadPart * (LONGLONG)k;
				if (has_deadline && target.QuadPart + game_work.QuadPart > deadline.QuadPart)
					continue;

				Limiter::WaitUntil(target);

				if (presents < th20_diag_presents_max)
					QueryPerformanceCounter(&present_time[presents]);
				++presents;

				// Where this presentation sits between the game's own one and the next one:
				// the frames of one game frame are spread evenly over it, so the k-th of
				// extras + 1 of them draws the state k/(extras + 1) frames along
				th20_extra_presentation((float)k / (float)(extras + 1));
			}
		}
	}

	// What the frame's presentations left the text list at (see the menus' text above)
	th20_text_records_end_check();

	// The objects measured above are what the next extra presentation would move. Report them
	// again after the presentation loop so a frame whose extras were all dropped for lack of time
	// does not briefly show zero, while a menu with no player still reports zero.
	const bool gameplay = th20_player() != nullptr;
	InterpolationDiag::Report(
		Config::InterpolatePlayerBody && gameplay && th20_player_motion.tracked ? 1u : 0u,
		Config::InterpolatePlayerBody && gameplay ? th20_options_live : 0u,
		Config::InterpolatePlayerShots && gameplay ? th20_shots_in_play : 0u,
		Config::InterpolateBulletsAndLasers && gameplay ? th20_bullets_moved : 0u,
		Config::InterpolateBulletsAndLasers && gameplay ? th20_lasers_projected : 0u);

	// Record the frame for the diagnostics
	{
		Th20DiagFrame& frame = th20_diag_frames[th20_diag_count % th20_diag_frames_max];
		frame.base = base;
		frame.presents = presents;
		for (unsigned int p = 0; p < th20_diag_presents_max; ++p)
			frame.present_time[p] = p < presents ? present_time[p] : base;
		++th20_diag_count;
	}

	// U dumps the diagnostics
	return result;
}

// The replay target has to be refreshed from a presentation even when frame interpolation is
// off. At a high replay fast-forward rate the game's clock can stay behind its own update path,
// so TickUntil() is not reached and the shoot key release would otherwise remain unnoticed.
// This hook keeps the game's present path intact; it only adds the target poll before Present.
static HRESULT th20_present_poll_hook() {
	Limiter::PollTargetFPS();

	IDirect3DDevice9* device = th20_device();
	if (device == nullptr)
		return E_FAIL;
	return d3d9_present_frame(device);
}

// The present the game sets up at each present call site: the renderer load, the device it returns,
// the arguments and the call itself, 39 bytes in all (see the comment above)
static const size_t th20_present_setup_size = 39;
static const DWORD th20_present_call_sites[] = {
	0x00419666, // FUN_004193E0
	0x004199B2, // FUN_004199A0
	0x00419B2E, // FUN_00419A50
};

// Takes over one of the game's Present calls. The renderer load at its start is 5 bytes, which is
// what the hook's call needs, so the hook goes over those 5 bytes, and the 34 bytes of setup that
// follow are jumped over - all five arguments are pushed inside them, so skipping them leaves the
// stack the way the game expects.
static bool th20_hook_present(DWORD address, DWORD hook_address) {
	BYTE* site = (BYTE*)rebase(address);
	DWORD renderer = rebase(0x005C4D40);

	// mov ecx, 005C4D40h : B9 40 4D 5C 00
	if (site[0] != 0xB9 || *(DWORD*)(site + 1) != renderer ||
		// call 00412730 : E8 <rel32>
		site[5] != 0xE8 || *(DWORD*)(site + 6) != rebase(0x00412730) - (rebase(address) + 10) ||
		// mov [ebp+?], eax / mov ?, [ebp+?] / mov ?, [?] / mov ?, [?+44h] / mov [ebp+?], ?
		site[10] != 0x89 || site[11] != 0x45 ||
		site[13] != 0x8B || (site[14] & 0xC7) != 0x45 || site[15] != site[12] ||
		site[16] != 0x8B ||
		site[18] != 0x8B || site[20] != 0x44 ||
		site[21] != 0x89 || (site[22] != 0x4D && site[22] != 0x55) ||
		// push 0 x4
		site[24] != 0x6A || site[25] != 0x00 || site[26] != 0x6A || site[27] != 0x00 ||
		site[28] != 0x6A || site[29] != 0x00 || site[30] != 0x6A || site[31] != 0x00 ||
		// mov ?, [ebp+?] / push ? / call [ebp+?]
		site[32] != 0x8B || (site[33] & 0xC7) != 0x45 || site[34] != site[12] ||
		(site[35] != 0x50 && site[35] != 0x51 && site[35] != 0x52 && site[35] != 0x53) ||
		site[36] != 0xFF || site[37] != 0x55 || site[38] != site[23]) {
		printf("th20 present call at 0x%x doesn't look like a known one, skipping!\n", address);
		return false;
	}

	{
		// The hook's call
		BYTE patch[5] = { 0xE8, 0x00, 0x00, 0x00, 0x00 };
		*(DWORD*)(patch + 1) = hook_address - ((DWORD)site + 5);
		patch_bytes(site, patch, sizeof(patch));
	}
	{
		// Jump over the setup and over the present call itself, so the code after it runs with
		// the result the hook left in eax
		BYTE patch[34];
		patch[0] = 0xE9;
		*(DWORD*)(patch + 1) = ((DWORD)site + th20_present_setup_size) - ((DWORD)site + 10);
		for (size_t i = 5; i < sizeof(patch); ++i)
			patch[i] = 0x90;
		patch_bytes(site + 5, patch, sizeof(patch));
	}
	return true;
}

// Takes over the three scene draw calls and returns how many of them matched. The caller decides
// what the hook does; the interpolation and the render index use different wrappers.
static unsigned int th20_patch_render_calls(void* hook) {
	unsigned int patched = 0;
	for (DWORD address : th20_render_call_sites) {
		BYTE* render_call = (BYTE*)rebase(address);
		// call 00412AA0
		if (render_call[0] == 0xE8 &&
			*(DWORD*)(render_call + 1) == rebase(0x00412AA0) - (rebase(address) + 5)) {
			patch_call(rebase(address), hook);
			++patched;
		} else {
			printf("th20 render call at 0x%x doesn't look like a known one, skipping!\n", address);
		}
	}
	return patched;
}

// The layer index replaces the two functions the 50 layer callbacks use to find their animations.
// Replacing those functions leaves the outer draw block, its lock, the render-state changes and the
// temporary list untouched.
static void th20_install_anm_layer_index() {
	unsigned int patched = 0;

	BYTE* primary = (BYTE*)rebase(0x0044A090);
	if (primary[0] == 0x55 && primary[1] == 0x8B && primary[2] == 0xEC) {
		patch_jmp(rebase(0x0044A090), (void*)th20_anm_select_primary);
		++patched;
	} else {
		printf("th20 primary layer select at 0x44A090 doesn't look like the known one, skipping!\n");
	}

	BYTE* secondary = (BYTE*)rebase(0x0044A210);
	if (secondary[0] == 0x55 && secondary[1] == 0x8B && secondary[2] == 0xEC) {
		patch_jmp(rebase(0x0044A210), (void*)th20_anm_select_secondary);
		++patched;
	} else {
		printf("th20 secondary layer select at 0x44A210 doesn't look like the known one, skipping!\n");
	}

	th20_anm_index_patched = patched;
	printf("Better render pipeline: %u of 2 th20 layer selection walk(s) taken over\n", patched);
}

// With interpolation off, the render block still needs a point where the layer index is rebuilt
// for the frame's draw walk. This hook only marks the index dirty and runs the original walk.
static void th20_install_anm_render_hook() {
	th20_render_patched = th20_patch_render_calls((void*)th20_anm_render_hook);
	th20_anm_index_reuse = th20_render_patched == th20_render_sites;
	printf("Better render pipeline: %u of %u th20 render call(s) mark the layer index dirty\n",
		th20_render_patched, th20_render_sites);
}

// Takes over the object render (only to watch what the scene is drawn with and where the tool's
// frame is) and the three presents
static void th20_install_interpolation() {
	// Take over the object render, only to remember what the scene is drawn with (see
	// th20_render_hook); the render itself runs exactly the way it always did
	th20_render_patched = th20_patch_render_calls((void*)th20_render_hook);
	if (Config::BetterRenderPipeline)
		th20_anm_index_reuse = th20_render_patched == th20_render_sites;

	{
		// The stage's draw callback creates the stage clear fade at 0x472FE8; an extra
		// presentation must skip that (see th20_fade_create_extra_guard)
		BYTE* fade_call = (BYTE*)rebase(0x00472FE8);
		if (fade_call[0] == 0xE8 &&
			*(DWORD*)(fade_call + 1) == rebase(0x004250C0) - (rebase(0x00472FE8) + 5)) {
			patch_call(rebase(0x00472FE8), (void*)th20_fade_create_extra_guard);
		} else {
			printf("th20 fade creation call at 0x472FE8 doesn't look like the known one, skipping!\n");
		}
	}

	// Catch the text manager where the loading thread builds it (see the menus' text above): the
	// call at 0x471084 is the one that hands the new object to FUN_0046C080, so taking that over is
	// what puts the object somewhere this can reach it
	{
		BYTE* site = (BYTE*)rebase(0x00471084);
		if (site[0] == 0xE8 &&
			*(DWORD*)(site + 1) == rebase(0x0046C080) - (rebase(0x00471084) + 5))
			patch_call(rebase(0x00471084), (void*)th20_text_constructor_hook);
		else
			printf("th20 text constructor call at 0x471084 doesn't look like a known one, skipping!\n");
	}

	// Take over the presents in the frame functions (see th20_hook_present)
	for (DWORD address : th20_present_call_sites) {
		if (th20_hook_present(address, (DWORD)&th20_present_hook))
			++th20_present_patched;
	}
	printf("Frame interpolation: %u render call(s) and %u present call(s) taken over (setting %d)\n",
		th20_render_patched, th20_present_patched,
		Config::InterpolationFPS ? (int)Config::InterpolationFPS : Config::Interpolation);

	// The overlay shows the frame rate the frames are actually presented at, which only says
	// something (and is only higher than the game's own rate) with the interpolation on - so it is
	// only shown when that and the overlay are both on
	// (the overlay readouts are Config::ShowOverlay's business; see Limiter::Initialize)
	// ...and it goes right after the line the patch itself draws in the bottom left corner, rather
	// than at the bottom right corner of the window where it would sit on top of the frame rate and
	// slowdown readout thprac draws there (see overlay.h)
	overlay_set_present_rate_follow_text(true);
}

// When interpolation is off, the game still presents once per frame. Taking those presents over
// lets a release of the replay fast-forward key be noticed even when the game's own wait never
// reaches TickUntil(). Nothing from the interpolation path is installed here.
static void th20_install_present_polling() {
	unsigned int present_patched = 0;
	for (DWORD address : th20_present_call_sites) {
		if (th20_hook_present(address, (DWORD)&th20_present_poll_hook))
			++present_patched;
	}
	printf("Replay speed control: %u present call(s) taken over for target polling\n",
		present_patched);
}
