#include <stdio.h>
#include <string.h>
#include <Windows.h>
#include "games.h"
#include "d3d9_hook.h"
#include "overlay.h"
#include "tool_state.h"
#include "extra_state.h"
#include "game_specific.h"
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
#include <TlHelp32.h>
#include <stdint.h>
#include "config.h"
#include "patch_util.h"
#include "games/touhou125_render.h"
#include "games/touhou143_render.h"

bool FullRedraw::in_extra;

// Only the expired branch clears the draw flag. A repeat of an active fade
// skips the allocation but still executes the original flag and timer setup.
__declspec(naked) void FullRedraw::Fade128() {
	__asm {
		jge expired
		cmp byte ptr [FullRedraw::in_extra], 0
		jne repeatDraw
		push 004043B6h
		ret
	repeatDraw:
		mov edi, 004B6F58h
		push 00404465h
		ret
	expired:
		push 004044BEh
		ret
	}
}
__declspec(naked) void FullRedraw::Fade165() {
	__asm {
		jge expired
		cmp byte ptr [FullRedraw::in_extra], 0
		jne repeatDraw
		push 0040A08Bh
		ret
	repeatDraw:
		push 0040A16Ah
		ret
	expired:
		push 0040A1CCh
		ret
	}
}

// The menus draw their text through two lists of records the game keeps in the text object it holds
// at [0x4776E0]: the game's own printf-for-text call appends a record to one of them (0x68 bytes
// each, the first at +0x76C with its count at +0x896C, the second at +0x6F6C with its count at
// +0x8970 - FUN_00401530 appends to the first and FUN_004015C0 to the second, both of them bumping
// the count of theirs), and the drawing then walks the records that count covers (FUN_00401760 for
// the first list, whose loop at 0x4019CB compares its index with [obj+0x896C], and FUN_00401A50 for
// the second, at 0x401C19 with [obj+0x8970]). Both counts are cleared once per frame by
// FUN_004014F0, which is one of the object's own update tasks and so part of what the update walk
// does - which an extra presentation does not run. So an extra frame that draws the same screen
// while the lists still hold the records the game's own frame appended draws that text a second
// time on top of itself, which the alpha blending these screens use turns into text that looks a
// little denser than the game's own frame shows (and, on the screens whose layout state moves
// between records, into a visible second copy).
//
// So the counts the game's own run of the walk started from are kept here and put back before every
// extra presentation: each one then draws the records the game's own frame drew.
static const size_t th10_text_records = 0x896C;

static const size_t th10_text_records_count = 2;

static void* const th10_text_object = (void*)0x004776E0;

static unsigned int th10_text_saved[th10_text_records_count];

void FullRedraw::SaveText10() {
	void* text = *(void**)th10_text_object;
	for (size_t i = 0; i < th10_text_records_count; ++i)
		th10_text_saved[i] = text != nullptr
			? *(unsigned int*)((char*)text + th10_text_records + i * 4) : 0;
}

void FullRedraw::RestoreText10() {
	void* text = *(void**)th10_text_object;
	if (text == nullptr)
		return;
	for (size_t i = 0; i < th10_text_records_count; ++i)
		*(unsigned int*)((char*)text + th10_text_records + i * 4) = th10_text_saved[i];
}

static const size_t th10_fps_window = 0x14;       // where the current window started, a double

static const size_t th10_fps_state = 0x14;        // from here (the window start, a double) up to

static const size_t th10_fps_state_size = 0x24;   // +0x38: the window, the "too fast" count, the

unsigned char th10_fps_saved[0x24];

bool th10_fps_saved_valid;

void th10_fps_save() {
	void* fps = *th10_fps;
	th10_fps_saved_valid = fps != nullptr;
	if (th10_fps_saved_valid)
		memcpy(th10_fps_saved, (char*)fps + th10_fps_state, th10_fps_state_size);
}

// as_presentation is set when this is being put back for an extra presentation rather than for the
// game's own accounting: the rate the game shows is worked out once a one second window, and the
// game's own pass works it out from the count as it is *before* the pass puts itself into it (the
// bump is the task's last step). A presentation a few milliseconds later would find that window
// over, work the rate out again from the count that now has that pass in it, and show a rate one
// count higher for its one presentation (60.0 turning into 60.7 for five milliseconds, once a
// second - the little flicker in the corner). Its window start is left reading as the future so
// the guard at the top of the rate takes it as "the window starts now", which leaves the elapsed
// at 0: the rate is not worked out again and the value the game's own pass showed stays in place.
void FullRedraw::RestoreFps10(bool as_presentation) {
	void* fps = *th10_fps;
	if (!th10_fps_saved_valid || fps == nullptr)
		return;
	memcpy((char*)fps + th10_fps_state, th10_fps_saved, th10_fps_state_size);
	if (as_presentation) {
		const double future = 1.0e300;
		memcpy((char*)fps + th10_fps_window, &future, sizeof(future));
	}
}

// The text the game's screens draw (the pause menu, the replay screens and the small line of replay
// information the save replay screen shows) is laid out through a pool of per character records in the
// text object the game keeps at [0x4C2160]. Drawing a line walks that pool, and the game rewinds it
// once per frame - that is part of what the update walk does, which an extra presentation does not
// run. An extra frame that draws the same line without rewinding the pool first takes the slice after
// the one the game's own frame took (the counter at +0x1915C goes 0 -> 0x6B -> 0xD6, so it is the
// next 107 characters each time), and every character then comes out with the animation state those
// records were left in by the frame before: the line is drawn a second time, offset more and more
// along it. This is what the game's own run of the walk starts from, saved in the render hook and put
// back before every extra presentation, so each one draws the line exactly the way that frame did.
// The fields are the ones the game's own walk was measured to change, no more.
struct Th13TextPool {
	unsigned int write;      // +0x040: where the next character's record is taken from
	float left_off_x;        // +0x050: where the text was left off
	float left_off_y;        // +0x054
	float tail[8];           // +0x3CC: what the characters drawn last left behind
	unsigned int counter;    // +0x1915C: how far into the pool this frame's text has got
};

static Th13TextPool th13_text_pool = {};

void FullRedraw::SaveText13() {
	void* text = *(void**)0x004C2160;
	if (text == nullptr)
		return;
	th13_text_pool.write = *(unsigned int*)((char*)text + 0x040);
	th13_text_pool.left_off_x = *(float*)((char*)text + 0x050);
	th13_text_pool.left_off_y = *(float*)((char*)text + 0x054);
	for (int i = 0; i < 8; ++i)
		th13_text_pool.tail[i] = *(float*)((char*)text + 0x3CC + i * 4);
	th13_text_pool.counter = *(unsigned int*)((char*)text + 0x1915C);
}

void FullRedraw::RestoreText13() {
	void* text = *(void**)0x004C2160;
	if (text == nullptr)
		return;
	*(unsigned int*)((char*)text + 0x040) = th13_text_pool.write;
	*(float*)((char*)text + 0x050) = th13_text_pool.left_off_x;
	*(float*)((char*)text + 0x054) = th13_text_pool.left_off_y;
	for (int i = 0; i < 8; ++i)
		*(float*)((char*)text + 0x3CC + i * 4) = th13_text_pool.tail[i];
	*(unsigned int*)((char*)text + 0x1915C) = th13_text_pool.counter;
}

// ScreenInf writes into the executable's camera array. The draw callback at
// 0x4DC7C0 clears three XY pairs in each of groups 0..3, leaving group 5 alone.
struct Th20Shake {
	float offsets[4][3][2];

	static void* group(size_t index) {
		static const DWORD first = th20_rebase(0x005C50E4);
		return (void*)(first + index * 0x16C);
	}

	void Save() {
		for (size_t i = 0; i < _countof(offsets); ++i)
			memcpy(offsets[i], group(i), sizeof(offsets[i]));
	}

	void Restore() const {
		for (size_t i = 0; i < _countof(offsets); ++i)
			memcpy(group(i), offsets[i], sizeof(offsets[i]));
	}
};

void FullRedraw::Draw20(void* scene) {
	static Th20Shake before, after;
	if (!in_extra) {
		before.Save();
		th20_render_objects(scene);
		after.Save();
		return;
	}
	before.Restore();
	th20_render_objects(scene);
	after.Restore();
}

void FullRedraw::SaveText20() {
	th20_text_records = th20_text_count();
}

void FullRedraw::RestoreText20() {
	if (th20_text_object != nullptr &&
		th20_readable((char*)th20_text_object + th20_text_record_count, 4))
		*(unsigned int*)((char*)th20_text_object + th20_text_record_count) = th20_text_records;
}

// FUN_0043C8B0 builds a fade object and puts both of its tasks on the chains. The call from
// FUN_00402850 at 0x402A61 is the one that creates the stage clear fade from the render chain;
// an extra presentation must not create another one, which is what this wrapper does while
// FullRedraw::in_extra is set. The callers ignore the return value (the function only returns the new
// object), so nullptr is safe. Everything else goes through to the game's own factory.
static void* (__stdcall* th10_fade_create)(int mode, int duration, int a3, int a4, int a5) =
	(void*(__stdcall*)(int, int, int, int, int))0x0043C8B0;

void* __stdcall th10_fade_create_extra_guard(int mode, int duration, int a3, int a4, int a5) {
	if (FullRedraw::in_extra)
		return nullptr;
	return th10_fade_create(mode, duration, a3, a4, a5);
}

// FUN_004489E0 builds a fade object and puts its tasks on the chains. The call from the stage's
// draw callback at 0x40335B is the one that creates the stage clear fade; an extra presentation
// must not create another one, which is what this wrapper does while FullRedraw::in_extra is set. The
// callers ignore the return value, so nullptr is safe; everything else goes to the game's factory.
static void* (__stdcall* th11_fade_create)(int mode, int duration, int a3, int a4, int a5) =
	(void*(__stdcall*)(int, int, int, int, int))0x004489E0;

void* __stdcall th11_fade_create_extra_guard(int mode, int duration, int a3, int a4, int a5) {
	if (FullRedraw::in_extra)
		return nullptr;
	return th11_fade_create(mode, duration, a3, a4, a5);
}

// FUN_004529A0 builds a fade object and puts its tasks on the chains (six arguments, ret 18h).
// The call from the stage's draw callback at 0x40391D is the one that creates the stage clear
// fade; an extra presentation must not create another one. The callers ignore the return value,
// so nullptr is safe; everything else goes to the game's factory.
static void* (__stdcall* th12_fade_create)(int mode, int duration, int a3, int a4, int a5, int a6) =
	(void*(__stdcall*)(int, int, int, int, int, int))0x004529A0;

void* __stdcall th12_fade_create_extra_guard(int mode, int duration, int a3, int a4, int a5, int a6) {
	if (FullRedraw::in_extra)
		return nullptr;
	return th12_fade_create(mode, duration, a3, a4, a5, a6);
}

// The fade object is allocated inline by FUN_00406D90 (0x406FA8). While an extra is drawing, the
// call returns nullptr, which is exactly what the callback checks before building the fade
// (see the comment above). Everything else goes to the game's own operator new.
static void* (__cdecl* th13_operator_new)(size_t size) = (void*(__cdecl*)(size_t))0x0047A1E1;

void* __cdecl th13_fade_alloc_guard(size_t size) {
	if (FullRedraw::in_extra)
		return nullptr;
	return th13_operator_new(size);
}

static void* (__cdecl* th14_operator_new)(size_t size) = (void*(__cdecl*)(size_t))0x004854AF;

void* __cdecl th14_fade_alloc_guard(size_t size) {
	if (FullRedraw::in_extra)
		return nullptr;
	return th14_operator_new(size);
}

static void* (__cdecl* th15_operator_new)(size_t size) = (void*(__cdecl*)(size_t))0x0049039F;

static void* __cdecl th15_fade_alloc_guard(size_t size) {
	if (FullRedraw::in_extra)
		return nullptr;
	return th15_operator_new(size);
}

void Th15FullRedraw::Install() {
	// The stage's draw callback allocates the stage clear fade at 0x40EA1A; an extra
	// presentation must skip that (see th15_fade_alloc_guard)
	BYTE* fade_call = (BYTE*)0x0040EA1A;
	if (fade_call[0] == 0xE8 &&
		(DWORD)0x0040EA1F + *(DWORD*)(fade_call + 1) == 0x0049039F) {
		patch_call(0x0040EA1A, (void*)th15_fade_alloc_guard);
	} else {
		printf("th15 fade allocation at 0x40EA1A doesn't look like the known one, skipping!\n");
	}
}

// The fade creation block does not check its allocation for null (it dereferences the result
// immediately), so it cannot be skipped by making the allocation fail. Instead the branch that
// guards the block (0x40A1B2, `jge 0x40A2AD`) is replaced with a jump to this trampoline: during an
// extra pass it always takes the "no fade" path; otherwise it runs the game's own condition.
static __declspec(noinline) bool th16_is_extra() {
	return FullRedraw::in_extra;
}

void __declspec(naked) th16_fade_create_branch() {
	__asm {
		push eax
		push ecx
		push edx
		call th16_is_extra
		test al, al
		pop edx
		pop ecx
		pop eax
		jne skip
		cmp dword ptr [edi + 66CCh], 1Eh
		jge skip
		mov ecx, 0040A1B8h
		jmp ecx
	skip:
		mov ecx, 0040A2ADh
		jmp ecx
	}
}

__declspec(noinline) bool th17_is_extra() {
	return FullRedraw::in_extra;
}

// The fade creation block does not check its allocation for null (it dereferences the result
// immediately), so it cannot be skipped by making the allocation fail. Instead the branch that
// guards the block (0x41C488, `jge 0x41C5A3`) is replaced with a jump to this trampoline: during an
// extra pass it always takes the "no fade" path; otherwise it runs the game's own condition.
static __declspec(noinline) bool th18_is_extra() {
	return FullRedraw::in_extra;
}

void __declspec(naked) th18_fade_create_branch() {
	__asm {
		push eax
		push ecx
		push edx
		call th18_is_extra
		test al, al
		pop edx
		pop ecx
		pop eax
		jne skip
		cmp dword ptr [edi + 347Ch], 1Eh
		jge skip
		mov ecx, 0041C48Eh
		jmp ecx
	skip:
		mov ecx, 0041C5A3h
		jmp ecx
	}
}

static __declspec(noinline) bool th185_is_extra() {
	return FullRedraw::in_extra;
}

// 0x425008 branches around the fade creation when the stage timer has reached 30. During an extra
// render it always takes the branch, without creating another object or registering more tasks.
void __declspec(naked) th185_fade_create_branch() {
	__asm {
		push eax
		push ecx
		push edx
		call th185_is_extra
		test al, al
		pop edx
		pop ecx
		pop eax
		jne skip
		cmp dword ptr [edi + 347Ch], 1Eh
		jge skip
		mov ecx, 0042500Eh
		jmp ecx
	skip:
		mov ecx, 00425139h
		jmp ecx
	}
}

// FUN_004B9F00 is a seven argument fastcall (ECX/EDX for the first two, the rest on the stack,
// caller cleans). The call from FUN_004EC550 at 0x4EC75B is the stage clear fade; an extra
// presentation must skip it. The caller ignores the return value, so 0 is safe.
static int (__fastcall* th19_fade_create)(int a1, int a2, int a3, int a4, int a5, int a6, int a7) =
	(int(__fastcall*)(int, int, int, int, int, int, int))th19_rebase(0x004B9F00);

int __fastcall th19_fade_create_extra_guard(int a1, int a2, int a3, int a4, int a5, int a6, int a7) {
	if (FullRedraw::in_extra)
		return 0;
	return th19_fade_create(a1, a2, a3, a4, a5, a6, a7);
}

static void (__cdecl* th20_fade_create)(int mode, int duration, int a3, int a4, int a5, int a6) =
	(void(__cdecl*)(int, int, int, int, int, int))th20_rebase(0x004250C0);

void __cdecl th20_fade_create_extra_guard(int mode, int duration, int a3, int a4, int a5, int a6) {
	if (FullRedraw::in_extra)
		return;
	th20_fade_create(mode, duration, a3, a4, a5, a6);
}

// th125 uses a separate scene snapshot and presentation result.
static auto th125_reset_sprite_queue = (void(*)())0x00458E90;

static auto th125_draw_sprite_queue_address = (void*)0x00458ED0;

static auto th125_render_objects = (void(*)())0x004619D0;

static auto th125_prepare_render_address = (void*)0x00429FA0;

static auto th125_camera_setup_address = (void*)0x0042A580;

static DWORD* const th125_render_flag = (DWORD*)0x004D1660;

static void** const th125_camera_current = (void**)0x004D121C;

static DWORD* const th125_camera_kind = (DWORD*)0x004D1220;

// sub_429FA0 takes its context in EDI.
static void __declspec(naked) th125_prepare_render() {
	__asm {
		push edi
		mov edi, 004D0CD0h
		call dword ptr [th125_prepare_render_address]
		pop edi
		ret
	}
}

// sub_458ED0 takes the sprite queue owner in ESI.
static void __declspec(naked) th125_draw_sprite_queue() {
	__asm {
		push esi
		mov esi, dword ptr ds:[004D0CB4h]
		call dword ptr [th125_draw_sprite_queue_address]
		pop esi
		ret
	}
}

// sub_42A580 takes the current camera in EDI.
static void __declspec(naked) th125_camera_setup() {
	__asm {
		push edi
		mov edi, dword ptr ds:[004D121Ch]
		call dword ptr [th125_camera_setup_address]
		pop edi
		ret
	}
}

// The extra draw changes the text manager while it builds and consumes the
// frame's text, and the cameras while its draw callbacks select a view. Save
// those owners, no game manager. In particular, dword_4B6898 is owned by the
// stage worker; copying its 0x78 bytes here can put back an old hold bit after
// that worker has advanced the stage.
//
// The text task pointers at +0x0C, +0x10 and +0x1C848 are deliberately outside
// the saved range. The loader creates the AsciiInf object before it creates
// those nodes, so restoring the whole object could overwrite a live node with
// zero.
static void** const th125_text_manager = (void**)0x004B6770;

static void** const th125_task_manager = (void**)0x004D0C50;

static void** const th125_sprite_queue = (void**)0x004D0CB4;

static void** const th125_text_anm_resource = (void**)0x004D1258;

static void** const th125_loading_manager = (void**)0x004B68A8;

static void** const th125_stage_thread = (void**)0x004B6784;

static const size_t th125_text_dynamic_offset = 0x98C;

static const size_t th125_text_dynamic_size = 0x1BEB4;

static const size_t th125_camera_size = 0x118;

static const size_t th125_camera_count = 3;

static const size_t th125_camera_bytes = th125_camera_size * th125_camera_count;

static void* const th125_camera_array = (void*)0x004D0ED4;

static const size_t th125_queue_counters_offset = 0xA0;

static const size_t th125_queue_counters_size = 4 * sizeof(DWORD);

static void* const th125_queue_cache_base = (void*)0x004BD640;

static const size_t th125_queue_cache_size = 0x18;

static float* const th125_scene_shake = (float*)0x004D11EC;

static const size_t th125_queue_screen_offset = 0xB0;

static const size_t th125_background_data = 0x10;

static const size_t th125_background_vm_pool = 0x1C8;

static const size_t th125_background_vm_size = 0x4BC;

static const size_t th125_background_vm_max = 256;

static const size_t th125_fixed_render_anm_size = 0x4BC;

static void* const th125_fixed_render_anm_slots[] = {
	(void*)0x004D0E8C,
	(void*)0x004D0E90,
	(void*)0x004D0E94,
};

static const size_t th125_fixed_render_anm_count =
	sizeof(th125_fixed_render_anm_slots) / sizeof(th125_fixed_render_anm_slots[0]);

struct Th125DrawSnapshot {
	void* text;
	void* queue;
	void* camera;
	void* background;
	void* background_vms;
	size_t background_vm_count;
	DWORD camera_kind;
	DWORD render_flag;
	unsigned char cameras[th125_camera_bytes];
	unsigned char queue_cache[th125_queue_cache_size];
	DWORD queue_counters[4];
	float screen_offset[2];
	float shake[2];
	bool text_valid;
	bool queue_valid;
	bool background_vms_valid;
};

static Th125DrawSnapshot th125_render_start;

static Th125DrawSnapshot th125_live;

static unsigned char th125_render_start_text[th125_text_dynamic_size];

static unsigned char th125_live_text[th125_text_dynamic_size];

static unsigned char
	th125_render_start_background_vms[th125_background_vm_max * th125_background_vm_size];

static unsigned char
	th125_live_background_vms[th125_background_vm_max * th125_background_vm_size];

static void* th125_render_start_anms[th125_fixed_render_anm_count];

static void* th125_live_anms[th125_fixed_render_anm_count];

static bool th125_render_start_anm_valid[th125_fixed_render_anm_count];

static bool th125_live_anm_valid[th125_fixed_render_anm_count];

static unsigned char
	th125_render_start_anm_data[th125_fixed_render_anm_count * th125_fixed_render_anm_size];

static unsigned char
	th125_live_anm_data[th125_fixed_render_anm_count * th125_fixed_render_anm_size];

static bool th125_in_extra;

static IDirect3DSurface9* th125_background_surface;

static IDirect3DDevice9* th125_background_surface_device;

static D3DSURFACE_DESC th125_background_surface_desc;

static unsigned int th125_state_mismatches;

static unsigned int th125_text_changed_max;

static unsigned int th125_draw_task_removal_guards;

static unsigned int th125_queue_cache_changed_max;

static float th125_shake_observed_max;

static unsigned int th125_background_vm_changed_max;

static size_t th125_background_vm_count_seen;

static unsigned int th125_background_surface_captures;

static unsigned int th125_background_surface_restores;

static unsigned int th125_background_surface_failures;

static unsigned int th125_fixed_render_anm_changed_max[th125_fixed_render_anm_count];

struct Th125SceneIdentity {
	void* bullet_manager;
	void* ecl_manager;
	void* item_manager;
	void* player;
	void* scene;
	void* background;
	DWORD mode;
};

static Th125SceneIdentity th125_render_identity;

static Th125SceneIdentity th125_scene_identity() {
	Th125SceneIdentity identity = {};
	identity.bullet_manager = *(void**)0x004B677C;
	identity.ecl_manager = *(void**)0x004B678C;
	identity.item_manager = *(void**)0x004B68A0;
	identity.player = *(void**)0x004B68C8;
	identity.scene = *(void**)0x004B6898;
	identity.background = *(void**)0x004B6778;
	identity.mode = *(DWORD*)0x004D1228;
	return identity;
}

static bool th125_same_scene(const Th125SceneIdentity& a, const Th125SceneIdentity& b) {
	return a.bullet_manager == b.bullet_manager &&
		a.ecl_manager == b.ecl_manager &&
		a.item_manager == b.item_manager &&
		a.player == b.player &&
		a.scene == b.scene &&
		a.background == b.background &&
		a.mode == b.mode;
}

static bool th125_runtime_ready() {
	if (th125_device() == nullptr ||
		*th125_text_manager == nullptr ||
		*th125_task_manager == nullptr ||
		*th125_sprite_queue == nullptr ||
		*th125_text_anm_resource == nullptr) {
		return false;
	}

	void* loading = *th125_loading_manager;
	if (loading != nullptr) {
		if ((*(DWORD*)loading & 2) != 0 ||
			*(int*)((char*)loading + 0x4F8) == 0) {
			return false;
		}
		HANDLE thread = *(HANDLE*)((char*)loading + 0x14);
		if (thread != nullptr && WaitForSingleObject(thread, 0) == WAIT_TIMEOUT)
			return false;
	}

	void* stage_thread = *th125_stage_thread;
	if (stage_thread != nullptr &&
		*(DWORD*)((char*)stage_thread + 0x30) != 1) {
		return false;
	}
	return true;
}

static __declspec(noinline) bool th125_is_extra() {
	return th125_in_extra;
}

struct Th125DrawProbeEntry {
	void* callback;
	void* object;
	DWORD priority;
	unsigned int calls;
};

static const size_t th125_draw_probe_capacity = 64;

static Th125DrawProbeEntry th125_draw_probe[th125_draw_probe_capacity];

static size_t th125_draw_probe_count;

static Th125DrawProbeEntry* th125_draw_probe_entry(void* callback, void* object) {
	for (size_t i = 0; i < th125_draw_probe_count; ++i) {
		if (th125_draw_probe[i].callback == callback &&
			th125_draw_probe[i].object == object) {
			return &th125_draw_probe[i];
		}
	}
	if (th125_draw_probe_count >= th125_draw_probe_capacity)
		return nullptr;
	Th125DrawProbeEntry& entry = th125_draw_probe[th125_draw_probe_count++];
	entry = {};
	entry.callback = callback;
	entry.object = object;
	entry.priority = 0;
	return &entry;
}

static void th125_draw_probe_collect() {
	th125_draw_probe_count = 0;
	void* manager = *th125_task_manager;
	if (manager == nullptr)
		return;
	void* node = *(void**)((char*)manager + 0x3C);
	for (size_t guard = 0; node != nullptr && guard < 256; ++guard) {
		void* task = *(void**)node;
		void* next = *(void**)((char*)node + 4);
		if (task != nullptr) {
			void* callback = *(void**)((char*)task + 8);
			void* object = *(void**)((char*)task + 32);
			if (callback != nullptr) {
				Th125DrawProbeEntry* entry =
					th125_draw_probe_entry(callback, object);
				if (entry != nullptr) {
					entry->priority = *(DWORD*)task;
					++entry->calls;
				}
			}
		}
		node = next;
	}
}

// The draw walk removes a task when its callback returns zero. An extra pass must
// be able to repeat callbacks without changing the chain the game will use next.
static void (__fastcall* th125_remove_draw_task)(void*, void*) =
	(void(__fastcall*)(void*, void*))0x00461C40;

void __fastcall th125_remove_draw_task_extra_guard(void* manager, void* task) {
	if (th125_in_extra) {
		++th125_draw_task_removal_guards;
		return;
	}
	th125_remove_draw_task(manager, task);
}

void th125_release_background_surface() {
	if (th125_background_surface != nullptr) {
		th125_background_surface->Release();
		th125_background_surface = nullptr;
	}
	th125_background_surface_device = nullptr;
	th125_background_surface_desc = {};
}

static bool th125_background_surface_ready(IDirect3DDevice9* device) {
	IDirect3DSurface9* source = *(IDirect3DSurface9**)0x004D0E7C;
	D3DSURFACE_DESC desc = {};
	if (device == nullptr || source == nullptr ||
		FAILED(source->GetDesc(&desc)) ||
		desc.MultiSampleType != D3DMULTISAMPLE_NONE ||
		desc.Width == 0 || desc.Height == 0) {
		return false;
	}
	if (th125_background_surface != nullptr &&
		th125_background_surface_device == device &&
		th125_background_surface_desc.Width == desc.Width &&
		th125_background_surface_desc.Height == desc.Height &&
		th125_background_surface_desc.Format == desc.Format) {
		return true;
	}
	th125_release_background_surface();
	if (FAILED(device->CreateRenderTarget(desc.Width, desc.Height, desc.Format,
		D3DMULTISAMPLE_NONE, 0, FALSE, &th125_background_surface, nullptr))) {
		th125_background_surface = nullptr;
		return false;
	}
	th125_background_surface_device = device;
	th125_background_surface_desc = desc;
	return true;
}

static int __fastcall th125_background_commit_guard(void* self, void*) {
	const int result = ((int(__thiscall*)(void*))0x00428DC0)(self);
	IDirect3DDevice9* device = th125_device();
	IDirect3DSurface9* source = *(IDirect3DSurface9**)0x004D0E7C;
	if (device == nullptr || source == nullptr) {
		++th125_background_surface_failures;
		return result;
	}
	if (th125_in_extra) {
		if (th125_background_surface == nullptr ||
			th125_background_surface_device != device ||
			FAILED(device->StretchRect(th125_background_surface, nullptr, source,
				nullptr, D3DTEXF_NONE))) {
			++th125_background_surface_failures;
		} else {
			++th125_background_surface_restores;
		}
	} else if (!th125_background_surface_ready(device) ||
		FAILED(device->StretchRect(source, nullptr, th125_background_surface,
			nullptr, D3DTEXF_NONE))) {
		++th125_background_surface_failures;
	} else {
		++th125_background_surface_captures;
	}
	return result;
}

static void th125_install_background_commit_guard() {
	void* manager = *th125_task_manager;
	if (manager == nullptr)
		return;
	void* node = *(void**)((char*)manager + 0x3C);
	for (size_t guard = 0; node != nullptr && guard < 256; ++guard) {
		void* task = *(void**)node;
		void* next = *(void**)((char*)node + 4);
		if (task != nullptr) {
			void** callback = (void**)((char*)task + 8);
			if (*callback == (void*)0x00428DC0)
				*callback = (void*)th125_background_commit_guard;
		}
		node = next;
	}
}

static void th125_capture_draw_state(Th125DrawSnapshot& snapshot,
	unsigned char* text_storage, unsigned char* background_vm_storage) {
	snapshot.text = *th125_text_manager;
	snapshot.text_valid = false;
	if (snapshot.text != nullptr) {
		memcpy(text_storage, (unsigned char*)snapshot.text + th125_text_dynamic_offset,
			th125_text_dynamic_size);
		snapshot.text_valid = true;
	}

	memcpy(snapshot.cameras, th125_camera_array, th125_camera_bytes);
	snapshot.camera = *th125_camera_current;
	snapshot.camera_kind = *th125_camera_kind;
	snapshot.render_flag = *th125_render_flag;
	snapshot.shake[0] = th125_scene_shake[0];
	snapshot.shake[1] = th125_scene_shake[1];

	snapshot.queue = *th125_sprite_queue;
	snapshot.queue_valid = false;
	if (snapshot.queue != nullptr) {
		memcpy(snapshot.queue_counters,
			(unsigned char*)snapshot.queue + th125_queue_counters_offset,
			th125_queue_counters_size);
		memcpy(snapshot.queue_cache,
			(unsigned char*)th125_queue_cache_base + (size_t)snapshot.queue,
			th125_queue_cache_size);
		memcpy(snapshot.screen_offset,
			(unsigned char*)snapshot.queue + th125_queue_screen_offset,
			sizeof(snapshot.screen_offset));
		snapshot.queue_valid = true;
	}

	snapshot.background = *(void**)0x004B6778;
	snapshot.background_vms = nullptr;
	snapshot.background_vm_count = 0;
	snapshot.background_vms_valid = false;
	if (snapshot.background != nullptr) {
		const unsigned char* data =
			*(const unsigned char**)((const unsigned char*)snapshot.background +
				th125_background_data);
		if (data != nullptr) {
			const short count = *(const short*)(data + 2);
			snapshot.background_vms =
				*(void**)((unsigned char*)snapshot.background + th125_background_vm_pool);
			if (snapshot.background_vms != nullptr &&
				count > 0 && (size_t)count <= th125_background_vm_max) {
				snapshot.background_vm_count = (size_t)count;
				memcpy(background_vm_storage, snapshot.background_vms,
					snapshot.background_vm_count * th125_background_vm_size);
				snapshot.background_vms_valid = true;
			}
		}
	}
}

static bool th125_background_matches(const Th125DrawSnapshot& snapshot) {
	auto* background = *(unsigned char**)0x004B6778;
	if (background != snapshot.background)
		return false;
	if (!snapshot.background_vms_valid)
		return true;
	const auto* data = *(const unsigned char**)(background + th125_background_data);
	return data && *(const short*)(data + 2) == (int)snapshot.background_vm_count &&
		*(void**)(background + th125_background_vm_pool) == snapshot.background_vms;
}

// A repeat needs both snapshots to belong to the same objects. Check every
// slot before rewinding any of them, including slots absent in the first pass.
static bool th125_snapshots_match() {
	const auto& start = th125_render_start;
	const auto& live = th125_live;
	if (start.text != live.text || live.text != *th125_text_manager ||
		start.queue != live.queue || live.queue != *th125_sprite_queue ||
		start.background != live.background || start.background_vms != live.background_vms ||
		start.background_vm_count != live.background_vm_count ||
		!th125_background_matches(live))
		return false;
	for (size_t i = 0; i < th125_fixed_render_anm_count; ++i) {
		if (th125_render_start_anms[i] != th125_live_anms[i] ||
			th125_live_anms[i] != *(void**)th125_fixed_render_anm_slots[i])
			return false;
	}
	return true;
}

static bool th125_restore_draw_state(
	const Th125DrawSnapshot& snapshot, const unsigned char* text_storage,
	const unsigned char* background_vm_storage) {
	bool restored = snapshot.text_valid;
	if (snapshot.text_valid && *th125_text_manager == snapshot.text) {
		memcpy((unsigned char*)snapshot.text + th125_text_dynamic_offset,
			text_storage, th125_text_dynamic_size);
	} else if (snapshot.text_valid) {
		++th125_state_mismatches;
		restored = false;
	}

	memcpy(th125_camera_array, snapshot.cameras, th125_camera_bytes);
	*th125_camera_current = snapshot.camera;
	*th125_camera_kind = snapshot.camera_kind;
	*th125_render_flag = snapshot.render_flag;
	th125_scene_shake[0] = snapshot.shake[0];
	th125_scene_shake[1] = snapshot.shake[1];

	if (snapshot.queue_valid && *th125_sprite_queue == snapshot.queue) {
		memcpy((unsigned char*)snapshot.queue + th125_queue_counters_offset,
			snapshot.queue_counters, th125_queue_counters_size);
		memcpy((unsigned char*)th125_queue_cache_base + (size_t)snapshot.queue,
			snapshot.queue_cache, th125_queue_cache_size);
		memcpy((unsigned char*)snapshot.queue + th125_queue_screen_offset,
			snapshot.screen_offset, sizeof(snapshot.screen_offset));
	} else if (snapshot.queue_valid) {
		++th125_state_mismatches;
		restored = false;
	}

	if (snapshot.background_vms_valid) {
		if (th125_background_matches(snapshot)) {
			memcpy(snapshot.background_vms, background_vm_storage,
				snapshot.background_vm_count * th125_background_vm_size);
		} else {
			++th125_state_mismatches;
			restored = false;
		}
	}
	return restored;
}

static void th125_measure_extra_changes() {
	void* text = *th125_text_manager;
	if (!th125_live.text_valid || text == nullptr || text != th125_live.text)
		return;
	const unsigned char* current =
		(const unsigned char*)text + th125_text_dynamic_offset;
	unsigned int changed = 0;
	for (size_t byte = 0; byte < th125_text_dynamic_size; ++byte) {
		if (current[byte] != th125_live_text[byte])
			++changed;
	}
	if (changed > th125_text_changed_max)
		th125_text_changed_max = changed;
}

static void th125_measure_queue_cache_changes() {
	void* queue = *th125_sprite_queue;
	if (!th125_live.queue_valid || queue == nullptr || queue != th125_live.queue)
		return;
	const unsigned char* current =
		(const unsigned char*)th125_queue_cache_base + (size_t)queue;
	unsigned int changed = 0;
	for (size_t byte = 0; byte < th125_queue_cache_size; ++byte) {
		if (current[byte] != th125_live.queue_cache[byte])
			++changed;
	}
	if (changed > th125_queue_cache_changed_max)
		th125_queue_cache_changed_max = changed;
}

static void th125_measure_background_vm_changes() {
	th125_background_vm_count_seen = th125_live.background_vm_count;
	if (!th125_live.background_vms_valid || !th125_background_matches(th125_live)) {
		return;
	}
	const unsigned char* current = (const unsigned char*)th125_live.background_vms;
	unsigned int changed = 0;
	const size_t bytes = th125_live.background_vm_count * th125_background_vm_size;
	for (size_t byte = 0; byte < bytes; ++byte) {
		if (current[byte] != th125_live_background_vms[byte])
			++changed;
	}
	if (changed > th125_background_vm_changed_max)
		th125_background_vm_changed_max = changed;
}

static void th125_capture_fixed_render_anms(void** objects, bool* valid,
	unsigned char* storage) {
	for (size_t i = 0; i < th125_fixed_render_anm_count; ++i) {
		objects[i] = *(void**)th125_fixed_render_anm_slots[i];
		valid[i] = objects[i] != nullptr;
		if (valid[i]) {
			memcpy(storage + i * th125_fixed_render_anm_size, objects[i],
				th125_fixed_render_anm_size);
		}
	}
}

static bool th125_restore_fixed_render_anms(void* const* objects, const bool* valid,
	const unsigned char* storage) {
	bool restored = true;
	for (size_t i = 0; i < th125_fixed_render_anm_count; ++i) {
		if (!valid[i])
			continue;
		void* current = *(void**)th125_fixed_render_anm_slots[i];
		if (current != objects[i]) {
			++th125_state_mismatches;
			restored = false;
			continue;
		}
		memcpy(current, storage + i * th125_fixed_render_anm_size,
			th125_fixed_render_anm_size);
	}
	return restored;
}

static void th125_measure_fixed_render_anm_changes() {
	for (size_t i = 0; i < th125_fixed_render_anm_count; ++i) {
		if (!th125_render_start_anm_valid[i])
			continue;
		void* current = *(void**)th125_fixed_render_anm_slots[i];
		if (current != th125_render_start_anms[i])
			continue;
		const unsigned char* bytes = (const unsigned char*)current;
		const unsigned char* saved =
			th125_render_start_anm_data + i * th125_fixed_render_anm_size;
		unsigned int changed = 0;
		for (size_t byte = 0; byte < th125_fixed_render_anm_size; ++byte) {
			if (bytes[byte] != saved[byte])
				++changed;
		}
		if (changed > th125_fixed_render_anm_changed_max[i])
			th125_fixed_render_anm_changed_max[i] = changed;
	}
}

static D3DVIEWPORT9 th125_scene_viewport = {};

static D3DMATRIX th125_scene_world = {};

static D3DMATRIX th125_scene_view = {};

static D3DMATRIX th125_scene_projection = {};

static bool th125_scene_transforms;

static const D3DRENDERSTATETYPE th125_scene_state_types[] = {
	D3DRS_ZENABLE,
	D3DRS_ZWRITEENABLE,
	D3DRS_ALPHATESTENABLE,
	D3DRS_SRCBLEND,
	D3DRS_DESTBLEND,
	D3DRS_CULLMODE,
	D3DRS_ZFUNC,
	D3DRS_ALPHAREF,
	D3DRS_ALPHAFUNC,
	D3DRS_DITHERENABLE,
	D3DRS_ALPHABLENDENABLE,
	D3DRS_FOGENABLE,
	D3DRS_SPECULARENABLE,
	D3DRS_FOGCOLOR,
	D3DRS_FOGTABLEMODE,
	D3DRS_FOGSTART,
	D3DRS_FOGEND,
	D3DRS_FOGDENSITY,
	D3DRS_LIGHTING,
	D3DRS_FOGVERTEXMODE,
	D3DRS_CLIPPING,
	D3DRS_TEXTUREFACTOR,
	D3DRS_SCISSORTESTENABLE,
	D3DRS_COLORWRITEENABLE,
	D3DRS_BLENDOP,
	D3DRS_SEPARATEALPHABLENDENABLE,
	D3DRS_SRCBLENDALPHA,
	D3DRS_DESTBLENDALPHA,
	D3DRS_BLENDOPALPHA,
};

static const size_t th125_scene_state_count =
	sizeof(th125_scene_state_types) / sizeof(th125_scene_state_types[0]);

static DWORD th125_scene_render_states[th125_scene_state_count] = {};

static bool th125_scene_render_states_valid;

static IDirect3DStateBlock9* th125_render_start_state;

static unsigned int th125_render_state_capture_failures;

static unsigned int th125_render_state_apply_failures;

static unsigned int th125_render_state_fallbacks;

static unsigned int th125_render_state_block_applies;

static unsigned int th125_live_state_capture_failures;

static unsigned int th125_live_state_apply_failures;

static IDirect3DStateBlock9* th125_capture_device_state(IDirect3DDevice9* device) {
	IDirect3DStateBlock9* state = nullptr;
	if (device == nullptr ||
		FAILED(device->CreateStateBlock(D3DSBT_ALL, &state)) ||
		state == nullptr) {
		if (state != nullptr)
			state->Release();
		return nullptr;
	}
	if (FAILED(state->Capture())) {
		state->Release();
		return nullptr;
	}
	return state;
}

static void th125_capture_scene_render_states(IDirect3DDevice9* device) {
	th125_scene_render_states_valid = false;
	if (device == nullptr)
		return;
	for (size_t i = 0; i < th125_scene_state_count; ++i) {
		if (FAILED(device->GetRenderState(
			th125_scene_state_types[i], &th125_scene_render_states[i]))) {
			return;
		}
	}
	th125_scene_render_states_valid = true;
}

static void th125_apply_scene_render_states(IDirect3DDevice9* device) {
	if (device == nullptr || !th125_scene_render_states_valid)
		return;
	for (size_t i = 0; i < th125_scene_state_count; ++i) {
		device->SetRenderState(
			th125_scene_state_types[i], th125_scene_render_states[i]);
	}
}

void Th125FullRedraw::Render() {
	IDirect3DDevice9* device = th125_device();
	const bool runtime_ready = th125_runtime_ready();
	th125_scene_render_states_valid = false;
	if (th125_render_start_state != nullptr) {
		th125_render_start_state->Release();
		th125_render_start_state = nullptr;
	}
	if (runtime_ready && device != nullptr) {
		device->GetViewport(&th125_scene_viewport);
		th125_scene_transforms =
			SUCCEEDED(device->GetTransform(D3DTS_WORLD, &th125_scene_world)) &&
			SUCCEEDED(device->GetTransform(D3DTS_VIEW, &th125_scene_view)) &&
			SUCCEEDED(device->GetTransform(D3DTS_PROJECTION, &th125_scene_projection));
		th125_capture_scene_render_states(device);
		th125_render_start_state = th125_capture_device_state(device);
		if (th125_render_start_state == nullptr)
			++th125_render_state_capture_failures;
	}

	if (runtime_ready) {
		th125_install_background_commit_guard();
		th125_capture_draw_state(th125_render_start, th125_render_start_text,
			th125_render_start_background_vms);
		th125_capture_fixed_render_anms(th125_render_start_anms,
			th125_render_start_anm_valid, th125_render_start_anm_data);
	}
	const float shake_x =
		th125_scene_shake[0] < 0.0f ? -th125_scene_shake[0] : th125_scene_shake[0];
	const float shake_y =
		th125_scene_shake[1] < 0.0f ? -th125_scene_shake[1] : th125_scene_shake[1];
	const float shake = shake_x > shake_y ? shake_x : shake_y;
	if (shake > th125_shake_observed_max)
		th125_shake_observed_max = shake;
	if (runtime_ready) {
		th125_player_measure();
		th125_lasers_measure();
	}
	const bool ready = runtime_ready && th125_render_start.text_valid;
	if (ready)
		th125_render_identity = th125_scene_identity();
	th125_frame_ready = ready;
	++th125_render_calls;
	th125_render_objects();
}

// thprac th125 combines GUI update and drawing at the three EndScene hooks:
// THGuiUpdate() runs GameGuiBegin, UI update, GameGuiEnd and GameGuiRender. Running
// it again advances input and ImGui. As with th09.5/th14.3, replay only its cached
// ImGui draw data. The supplied C9 build has these checked entry points.
static HMODULE th125_thprac_module;

static DWORD th125_thprac_lookup_time;

static bool th125_thprac_api_checked;

static bool th125_thprac_api_ready;

static unsigned int th125_thprac_redraws;

static unsigned int th125_thprac_module_misses;

static unsigned int th125_thprac_signature_misses;

static unsigned int th125_thprac_draw_data_misses;

static unsigned int th125_thprac_backend_waits;

static IDirect3DDevice9** th125_thprac_backend_device;

static bool th125_text_contains_ci(const wchar_t* text, const wchar_t* needle) {
	for (size_t start = 0; text[start] != L'\0'; ++start) {
		size_t i = 0;
		for (; needle[i] != L'\0'; ++i) {
			wchar_t a = text[start + i];
			wchar_t b = needle[i];
			if (a == L'\0')
				return false;
			if (a >= L'A' && a <= L'Z')
				a = (wchar_t)(a - L'A' + L'a');
			if (b >= L'A' && b <= L'Z')
				b = (wchar_t)(b - L'A' + L'a');
			if (a != b)
				break;
		}
		if (needle[i] == L'\0')
			return true;
	}
	return false;
}

static HMODULE th125_find_thprac_module() {
	if (th125_thprac_module != nullptr)
		return th125_thprac_module;

	const DWORD now = GetTickCount();
	if (th125_thprac_lookup_time != 0 &&
		(LONG)(now - th125_thprac_lookup_time) < 0) {
		return nullptr;
	}
	th125_thprac_lookup_time = now + 1000;

	HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, GetCurrentProcessId());
	if (snapshot == INVALID_HANDLE_VALUE) {
		++th125_thprac_module_misses;
		return nullptr;
	}

	MODULEENTRY32W entry = {};
	entry.dwSize = sizeof(entry);
	if (Module32FirstW(snapshot, &entry)) {
		do {
			if (th125_text_contains_ci(entry.szModule, L"thprac")) {
				th125_thprac_module = entry.hModule;
				break;
			}
		} while (Module32NextW(snapshot, &entry));
	}
	CloseHandle(snapshot);
	if (th125_thprac_module == nullptr)
		++th125_thprac_module_misses;
	return th125_thprac_module;
}

static bool th125_signature_matches(const unsigned char* address,
	const unsigned char* signature, const bool* mask, size_t size) {
	for (size_t i = 0; i < size; ++i) {
		if (mask[i] && address[i] != signature[i])
			return false;
	}
	return true;
}

static const unsigned char th125_thprac_get_draw_signature[] = {
	0xA1, 0x00, 0x00, 0x00, 0x00, 0x33, 0xC9, 0x8B, 0x80,
	0xF4, 0x1C, 0x00, 0x00, 0x8B, 0x00, 0x83, 0xC0, 0x34,
	0x38, 0x08, 0x0F, 0x44, 0xC1, 0xC3,
};

static const bool th125_thprac_get_draw_mask[] = {
	true, false, false, false, false, true, true, true, true,
	true, true, true, true, true, true, true, true, true,
	true, true, true, true, true, true,
};

static const unsigned char th125_thprac_check_signature[] = {
	0x83, 0xEC, 0x28, 0xA1, 0x00, 0x00, 0x00, 0x00, 0x33, 0xC4,
	0x89, 0x44, 0x24, 0x24, 0x56, 0x8B, 0x74, 0x24, 0x30, 0x39,
	0x35, 0x00, 0x00, 0x00, 0x00,
};

static const bool th125_thprac_check_mask[] = {
	true, true, true, true, false, false, false, false, true, true,
	true, true, true, true, true, true, true, true, true, true,
	true, false, false, false, false,
};

static const unsigned char th125_thprac_dx9_renderer_signature[] = {
	0x83, 0xEC, 0x30, 0xA1, 0x00, 0x00, 0x00, 0x00, 0x33, 0xC4,
	0x89, 0x44, 0x24, 0x2C, 0x55, 0x8B, 0x6C, 0x24, 0x38, 0x0F,
	0x57, 0xC0, 0x0F, 0x2F, 0x45, 0x1C,
};

static const bool th125_thprac_dx9_renderer_mask[] = {
	true, true, true, true, false, false, false, false, true, true,
	true, true, true, true, true, true, true, true, true, true,
	true, true, true, true, true, true,
};

static bool th125_prepare_thprac_api(HMODULE module) {
	if (th125_thprac_api_checked)
		return th125_thprac_api_ready;
	th125_thprac_api_checked = true;

	unsigned char* base = (unsigned char*)module;
	th125_thprac_api_ready =
		th125_signature_matches(base + 0x02A4C0,
			th125_thprac_get_draw_signature, th125_thprac_get_draw_mask,
			sizeof(th125_thprac_get_draw_signature)) &&
		th125_signature_matches(base + 0x08CDB0,
			th125_thprac_check_signature, th125_thprac_check_mask,
			sizeof(th125_thprac_check_signature)) &&
		th125_signature_matches(base + 0x08D200,
			th125_thprac_dx9_renderer_signature,
			th125_thprac_dx9_renderer_mask,
			sizeof(th125_thprac_dx9_renderer_signature));
	if (!th125_thprac_api_ready)
		++th125_thprac_signature_misses;
	else
		// 0x08CDC3 is `cmp dword ptr [g_pd3dDevice], esi`.
		// Read g_pd3dDevice's address from the following four-byte operand.
		th125_thprac_backend_device =
			(IDirect3DDevice9**)*(DWORD*)(base + 0x08CDC5);
	return th125_thprac_api_ready;
}

static bool th125_draw_thprac_overlay(IDirect3DDevice9* device) {
	HMODULE module = th125_find_thprac_module();
	if (module == nullptr || !th125_prepare_thprac_api(module))
		return false;

	unsigned char* base = (unsigned char*)module;
	auto get_draw_data = (void*(*)())(base + 0x02A4C0);
	auto check_device = (void(__cdecl*)(IDirect3DDevice9*))(base + 0x08CDB0);
	auto render_draw_data = (void(__cdecl*)(void*))(base + 0x08D200);

	IDirect3DDevice9* backend_device = th125_thprac_backend_device != nullptr
		? *th125_thprac_backend_device
		: nullptr;
	if (backend_device != device) {
		++th125_thprac_backend_waits;
		return false;
	}
	void* draw_data = get_draw_data();
	if (draw_data == nullptr) {
		++th125_thprac_draw_data_misses;
		return false;
	}
	check_device(device);
	render_draw_data(draw_data);
	++th125_thprac_redraws;
	return true;
}

// sub_404170 and sub_4045E0 are draw callbacks for the background object at
// [0x4B6778], but they also update its stage-intro fields. The second callback
// decrements the countdown through sub_463E60, and the first can create a
// 30-frame fade through sub_451720. Save only the fields those callbacks write.
static void** const th125_background_object = (void**)0x004B6778;

static void** const th125_stage_object = (void**)0x004B6784;

static const ExtraByteRange th125_background_ranges[] = {
	{ 0x54C,  0x08 }, // camera pointer and index
	{ 0x27B0, 0x0C }, // frame token, colour and pending update flag
	{ 0x3608, 0x24 }, // draw counters, transition flags and countdown
	{ 0x374C, 0x08 }, // background viewport placement
};

static const ExtraByteRange th125_stage_draw_ranges[] = {
	{ 0x6F4, 0x0C }, // cursor placement written by sub_40DE00
};

static ExtraRangeState th125_background_state = {
	th125_background_object, th125_background_ranges, _countof(th125_background_ranges), 0x377C
};

static ExtraRangeState th125_stage_draw_state = {
	th125_stage_object, th125_stage_draw_ranges, _countof(th125_stage_draw_ranges), 0x798
};

static unsigned int th125_background_changed_max;

static unsigned int th125_stage_draw_changed_max;

static void th125_extra_draw_state_save() {
	extra_range_state_save(&th125_background_state);
	void* stage = *th125_stage_object;
	if (stage && *(DWORD*)((char*)stage + 0x30) == 1)
		extra_range_state_save(&th125_stage_draw_state);
}

static void th125_extra_draw_state_restore() {
	extra_range_state_restore(&th125_background_state, &th125_background_changed_max);
	extra_range_state_restore(&th125_stage_draw_state, &th125_stage_draw_changed_max);
}

// sub_404170 initializes bg+0x3618 after creating the stage-intro fade. While
// replaying a draw, skip the allocation so an extra frame cannot register more
// fade tasks; the fields the callback writes are restored above afterwards.
static void* (__stdcall* th125_fade_create)(int, int, int, int, int) =
	(void*(__stdcall*)(int, int, int, int, int))0x00451720;

void* __stdcall th125_fade_create_extra_guard(
	int mode, int duration, int a3, int a4, int a5) {
	if (th125_in_extra)
		return nullptr;
	return th125_fade_create(mode, duration, a3, a4, a5);
}

bool FullRedraw::PhotoPass125(IDirect3DDevice9* device, float t) {
	if (device == nullptr || !th125_frame_ready ||
		!th125_runtime_ready() ||
		!th125_live.text_valid ||
		!th125_same_scene(th125_render_identity, th125_scene_identity())) {
		th125_frame_ready = false;
		return false;
	}
	if (!th125_snapshots_match()) {
		++th125_state_mismatches;
		th125_frame_ready = false;
		return false;
	}

	D3DVIEWPORT9 live_viewport = {};
	device->GetViewport(&live_viewport);

	IDirect3DStateBlock9* live_device_state =
		th125_capture_device_state(device);
	if (live_device_state == nullptr)
		++th125_live_state_capture_failures;

	// BeginScene can fail on a lost device. Leave the live game state intact.
	if (FAILED(device->BeginScene())) {
		if (live_device_state)
			live_device_state->Release();
		return false;
	}

	// Start from the same state the game's own draw callbacks saw. The text
	// manager needs more than a record count restored: its draw advances record
	// lifetimes and compacts the live records in the same pass.
	if (!th125_restore_draw_state(th125_render_start, th125_render_start_text,
		th125_render_start_background_vms) ||
		!th125_restore_fixed_render_anms(th125_render_start_anms,
			th125_render_start_anm_valid, th125_render_start_anm_data)) {
		// A slot changed after the preflight. Undo all writes to surviving
		// objects before abandoning this batch. No device state was set yet.
		th125_frame_ready = false;
		th125_restore_fixed_render_anms(th125_live_anms, th125_live_anm_valid,
			th125_live_anm_data);
		th125_restore_draw_state(th125_live, th125_live_text,
			th125_live_background_vms);
		device->EndScene();
		if (live_device_state)
			live_device_state->Release();
		return false;
	}
	th125_reset_sprite_queue();
	th125_camera_setup();
	th125_reset_sprite_queue();
	if (th125_scene_transforms) {
		device->SetTransform(D3DTS_WORLD, &th125_scene_world);
		device->SetTransform(D3DTS_VIEW, &th125_scene_view);
		device->SetTransform(D3DTS_PROJECTION, &th125_scene_projection);
	}
	if (th125_scene_viewport.Width != 0)
		device->SetViewport(&th125_scene_viewport);
	// The game's own pass left the depth buffer populated. Replaying 3D scene
	// geometry at equal depth is otherwise rejected and presents a black frame.
	device->Clear(0, nullptr, D3DCLEAR_ZBUFFER, 0, 1.0f, 0);
	*th125_render_flag = 0xFF;
	th125_prepare_render();
	if (th125_render_start_state != nullptr &&
		SUCCEEDED(th125_render_start_state->Apply())) {
		++th125_render_state_block_applies;
	} else {
		++th125_render_state_apply_failures;
		++th125_render_state_fallbacks;
		th125_apply_scene_render_states(device);
	}
	ToolState::ReadyToDraw();
	th125_project(t);

	th125_extra_draw_state_save();
	th125_draw_probe_collect();
	th125_in_extra = true;
	th125_render_objects();
	th125_in_extra = false;
	th125_extra_draw_state_restore();
	th125_measure_fixed_render_anm_changes();
	th125_restore_fixed_render_anms(th125_live_anms, th125_live_anm_valid,
		th125_live_anm_data);
	th125_restore_positions();

	th125_measure_extra_changes();
	th125_draw_sprite_queue();
	device->SetTexture(0, nullptr);
	if (Config::THPGuiUpdateFunc != nullptr)
		Config::THPGuiUpdateFunc();
	else
		th125_draw_thprac_overlay(device);
	const HRESULT end_result = device->EndScene();
	th125_measure_queue_cache_changes();
	th125_measure_background_vm_changes();

	// Keep the text and camera state the game had after its own draw and
	// screenshot work.
	th125_restore_draw_state(th125_live, th125_live_text,
		th125_live_background_vms);

	if (live_device_state != nullptr) {
		if (FAILED(live_device_state->Apply()))
			++th125_live_state_apply_failures;
		live_device_state->Release();
	}
	if (live_viewport.Width != 0)
		device->SetViewport(&live_viewport);

	HRESULT present_result = E_FAIL;
	if (SUCCEEDED(end_result)) {
		present_result = d3d9_hooked_device() == device
			? d3d9_present_bypassing_hooks()
			: d3d9_present_frame(device);
	}
	if (SUCCEEDED(present_result)) {
		overlay_mark_presentation();
		++th125_extra_presentations;
	}
	return SUCCEEDED(present_result);
}

void th125_draw_diagnostics(FILE* file) {
	fprintf(file, "extra draw state changes: background %u, stage %u, text %u byte(s)\n",
		th125_background_changed_max, th125_stage_draw_changed_max,
		th125_text_changed_max);
	fprintf(file, "extra queue render-cache changes: %u of %u byte(s), restored\n",
		th125_queue_cache_changed_max, (unsigned int)th125_queue_cache_size);
	fprintf(file, "extra background VM changes: %u byte(s), %u VM(s), restored\n",
		th125_background_vm_changed_max, (unsigned int)th125_background_vm_count_seen);
	fprintf(file, "background surface reuse: %u capture(s), %u restore(s), %u failure(s)\n",
		th125_background_surface_captures, th125_background_surface_restores,
		th125_background_surface_failures);
	fprintf(file, "extra fixed render-Anm changes:");
	for (size_t i = 0; i < th125_fixed_render_anm_count; ++i) {
		fprintf(file, " [%u] 0x%08x=%u",
			(unsigned int)i, (DWORD)th125_render_start_anms[i],
			th125_fixed_render_anm_changed_max[i]);
	}
	fprintf(file, " byte(s), restored\n");
	fprintf(file, "screen shake observed maximum: %.3f\n", th125_shake_observed_max);
	fprintf(file, "draw-task probe, last extra presentation:\n");
	for (size_t i = 0; i < th125_draw_probe_count; ++i) {
		const Th125DrawProbeEntry& entry = th125_draw_probe[i];
		fprintf(file, "  0x%08x -> 0x%08x priority=%u entries=%u\n",
			(DWORD)entry.callback, (DWORD)entry.object,
			entry.priority, entry.calls);
	}
	fprintf(file, "state snapshot mismatches: %u\n", th125_state_mismatches);
	fprintf(file, "blocked draw-task removals during extra passes: %u\n",
		th125_draw_task_removal_guards);
	fprintf(file, "full device state: block applies=%u, fallbacks=%u, "
		"render capture failures=%u, render apply failures=%u, "
		"live capture failures=%u, live apply failures=%u\n",
		th125_render_state_block_applies, th125_render_state_fallbacks,
		th125_render_state_capture_failures,
		th125_render_state_apply_failures, th125_live_state_capture_failures,
		th125_live_state_apply_failures);
	fprintf(file, "thprac draw-only: %u redraws, %u module misses, %u signature mismatches, "
		"%u draw-data misses, %u backend waits\n", th125_thprac_redraws,
		th125_thprac_module_misses, th125_thprac_signature_misses,
		th125_thprac_draw_data_misses, th125_thprac_backend_waits);
}

void th125_capture_live_frame() {
	if (th125_frame_ready && th125_runtime_ready() &&
		th125_same_scene(th125_render_identity, th125_scene_identity())) {
		th125_capture_draw_state(th125_live, th125_live_text,
			th125_live_background_vms);
		th125_capture_fixed_render_anms(th125_live_anms,
			th125_live_anm_valid, th125_live_anm_data);
	} else {
		th125_frame_ready = false;
	}
}

// th143 uses a separate scene snapshot and presentation result.
static auto th143_reset_sprite_queue = (int(*)())0x0047A870;

static auto th143_draw_sprite_queue = (int(__fastcall*)(void*))0x0047A8C0;

static auto th143_prepare_render = (int(__thiscall*)(void*))0x00444910;

static auto th143_camera_setup = (int(__stdcall*)(void*))0x00445190;

static DWORD* const th143_render_flag = (DWORD*)0x004E51D0;

static void* const th143_render_context = (void*)0x004E47D0;

static void* const th143_camera_object = (void*)0x004E4C58;

static void** const th143_camera_current = (void**)0x004E4EB0;

static DWORD* const th143_camera_kind = (DWORD*)0x004E4EB4;

// The scene transforms are taken before the game's object walk. Menus and pause
// screens can set their own camera, so an extra pass puts the scene values back.
static D3DVIEWPORT9 th143_scene_viewport = {};

static D3DMATRIX th143_scene_world = {};

static D3DMATRIX th143_scene_view = {};

static D3DMATRIX th143_scene_projection = {};

static bool th143_scene_transforms = false;

static const D3DRENDERSTATETYPE th143_saved_state_types[] = {
	D3DRS_ALPHABLENDENABLE,
	D3DRS_SRCBLEND,
	D3DRS_DESTBLEND,
	D3DRS_ZENABLE,
	D3DRS_ZWRITEENABLE,
	D3DRS_CULLMODE,
	D3DRS_LIGHTING,
	D3DRS_FOGENABLE,
	D3DRS_SCISSORTESTENABLE,
	D3DRS_COLORWRITEENABLE,
};

static const size_t th143_saved_state_count =
	sizeof(th143_saved_state_types) / sizeof(th143_saved_state_types[0]);

static DWORD th143_saved_states[th143_saved_state_count] = {};

static IDirect3DBaseTexture9* th143_scene_texture = nullptr;

static void th143_capture_scene_state() {
	IDirect3DDevice9* device = d3d9_hooked_device();
	if (device == nullptr)
		return;

	device->GetViewport(&th143_scene_viewport);
	th143_scene_transforms =
		SUCCEEDED(device->GetTransform(D3DTS_WORLD, &th143_scene_world)) &&
		SUCCEEDED(device->GetTransform(D3DTS_VIEW, &th143_scene_view)) &&
		SUCCEEDED(device->GetTransform(D3DTS_PROJECTION, &th143_scene_projection));
	for (size_t i = 0; i < th143_saved_state_count; ++i)
		device->GetRenderState(th143_saved_state_types[i], &th143_saved_states[i]);

	if (th143_scene_texture != nullptr) {
		th143_scene_texture->Release();
		th143_scene_texture = nullptr;
	}
	device->GetTexture(0, &th143_scene_texture);
}

static void th143_apply_scene_state(IDirect3DDevice9* device) {
	if (device == nullptr)
		return;
	if (th143_scene_transforms) {
		device->SetTransform(D3DTS_WORLD, &th143_scene_world);
		device->SetTransform(D3DTS_VIEW, &th143_scene_view);
		device->SetTransform(D3DTS_PROJECTION, &th143_scene_projection);
	}
	if (th143_scene_viewport.Width != 0)
		device->SetViewport(&th143_scene_viewport);
	for (size_t i = 0; i < th143_saved_state_count; ++i)
		device->SetRenderState(th143_saved_state_types[i], th143_saved_states[i]);
	device->SetTexture(0, th143_scene_texture);
}

// thprac's th143 module combines GUI construction and rendering in one hook before
// EndScene. Re-running that hook advances ImGui, while omitting it leaves the overlay
// out of two of every three presentations. th09.5 solved the same combined-hook case by
// replaying only ImGui::GetDrawData() with thprac's DX9 RenderDrawData.
//
// The supplied thprac_C9.exe is a monolithic build. Its relevant RVAs are:
//
//   +0x02A4C0  ImGui::GetDrawData()
//   +0x08CDB0  ImGui_ImplDX9_Check(device)
//   +0x08D200  ImGui_ImplDX9_RenderDrawData(draw_data)
//
// The functions are cdecl. The byte checks below make each call conditional on the
// expected code shape, so a mismatched tool build fails safely instead of jumping to a
// guessed address.
static HMODULE th143_thprac_module;

static DWORD th143_thprac_lookup_time;

static bool th143_thprac_api_checked;

static bool th143_thprac_api_ready;

static bool th143_text_contains_ci(const wchar_t* text, const wchar_t* needle) {
	for (size_t start = 0; text[start] != L'\0'; ++start) {
		size_t i = 0;
		for (; needle[i] != L'\0'; ++i) {
			wchar_t a = text[start + i];
			wchar_t b = needle[i];
			if (a == L'\0')
				return false;
			if (a >= L'A' && a <= L'Z')
				a = (wchar_t)(a - L'A' + L'a');
			if (b >= L'A' && b <= L'Z')
				b = (wchar_t)(b - L'A' + L'a');
			if (a != b)
				break;
		}
		if (needle[i] == L'\0')
			return true;
	}
	return false;
}

static HMODULE th143_find_thprac_module() {
	if (th143_thprac_module != nullptr)
		return th143_thprac_module;

	const DWORD now = GetTickCount();
	if (th143_thprac_lookup_time != 0 &&
		(LONG)(now - th143_thprac_lookup_time) < 0) {
		return nullptr;
	}
	th143_thprac_lookup_time = now + 1000;

	HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, GetCurrentProcessId());
	if (snapshot == INVALID_HANDLE_VALUE) {
		++th143_thprac_module_misses;
		return nullptr;
	}

	MODULEENTRY32W entry = {};
	entry.dwSize = sizeof(entry);
	if (Module32FirstW(snapshot, &entry)) {
		do {
			if (th143_text_contains_ci(entry.szModule, L"thprac")) {
				th143_thprac_module = entry.hModule;
				break;
			}
		} while (Module32NextW(snapshot, &entry));
	}
	CloseHandle(snapshot);
	if (th143_thprac_module == nullptr)
		++th143_thprac_module_misses;
	return th143_thprac_module;
}

static bool th143_signature_matches(const unsigned char* address,
	const unsigned char* signature, const bool* mask, size_t size) {
	for (size_t i = 0; i < size; ++i) {
		if (mask[i] && address[i] != signature[i])
			return false;
	}
	return true;
}

static const unsigned char th143_thprac_get_draw_signature[] = {
	0xA1, 0x00, 0x00, 0x00, 0x00, 0x33, 0xC9, 0x8B, 0x80,
	0xF4, 0x1C, 0x00, 0x00, 0x8B, 0x00, 0x83, 0xC0, 0x34,
	0x38, 0x08, 0x0F, 0x44, 0xC1, 0xC3,
};

static const bool th143_thprac_get_draw_mask[] = {
	true, false, false, false, false, true, true, true, true,
	true, true, true, true, true, true, true, true, true,
	true, true, true, true, true, true,
};

static const unsigned char th143_thprac_check_signature[] = {
	0x83, 0xEC, 0x28, 0xA1, 0x00, 0x00, 0x00, 0x00, 0x33, 0xC4,
	0x89, 0x44, 0x24, 0x24, 0x56, 0x8B, 0x74, 0x24, 0x30, 0x39,
	0x35, 0x00, 0x00, 0x00, 0x00,
};

static const bool th143_thprac_check_mask[] = {
	true, true, true, true, false, false, false, false, true, true,
	true, true, true, true, true, true, true, true, true, true,
	true, false, false, false, false,
};

static const unsigned char th143_thprac_dx9_renderer_signature[] = {
	0x83, 0xEC, 0x30, 0xA1, 0x00, 0x00, 0x00, 0x00, 0x33, 0xC4,
	0x89, 0x44, 0x24, 0x2C, 0x55, 0x8B, 0x6C, 0x24, 0x38, 0x0F,
	0x57, 0xC0, 0x0F, 0x2F, 0x45, 0x1C,
};

static const bool th143_thprac_dx9_renderer_mask[] = {
	true, true, true, true, false, false, false, false, true, true,
	true, true, true, true, true, true, true, true, true, true,
	true, true, true, true, true, true,
};

static bool th143_prepare_thprac_api(HMODULE module) {
	if (th143_thprac_api_checked)
		return th143_thprac_api_ready;
	th143_thprac_api_checked = true;

	unsigned char* base = (unsigned char*)module;
	th143_thprac_api_ready =
		th143_signature_matches(base + 0x02A4C0,
			th143_thprac_get_draw_signature, th143_thprac_get_draw_mask,
			sizeof(th143_thprac_get_draw_signature)) &&
		th143_signature_matches(base + 0x08CDB0,
			th143_thprac_check_signature, th143_thprac_check_mask,
			sizeof(th143_thprac_check_signature)) &&
		th143_signature_matches(base + 0x08D200,
			th143_thprac_dx9_renderer_signature,
			th143_thprac_dx9_renderer_mask,
			sizeof(th143_thprac_dx9_renderer_signature));
	if (!th143_thprac_api_ready)
		++th143_thprac_signature_misses;
	return th143_thprac_api_ready;
}

static bool th143_draw_thprac_overlay() {
	HMODULE module = th143_find_thprac_module();
	if (module == nullptr)
		return false;
	if (!th143_prepare_thprac_api(module))
		return false;

	unsigned char* base = (unsigned char*)module;
	auto get_draw_data = (void*(*)())(base + 0x02A4C0);
	auto check_device = (void(__cdecl*)(IDirect3DDevice9*))(base + 0x08CDB0);
	auto render_draw_data = (void(__cdecl*)(void*))(base + 0x08D200);

	IDirect3DDevice9* device = d3d9_hooked_device();
	if (device == nullptr)
		return false;
	check_device(device);
	void* draw_data = get_draw_data();
	if (draw_data == nullptr) {
		++th143_thprac_draw_data_misses;
		return false;
	}

	render_draw_data(draw_data);
	++th143_thprac_redraws;
	return true;
}

// The sprite manager's queue is deliberately not recreated here: 0x47A870 owns its
// initialization, and 0x47A8C0 owns both the state changes and advancement of its
// command buffers. Save the pre-present queue position and restore it after every
// extra pass, so the patch never leaves the next game frame with half-drawn batches.
struct Th143SpriteQueueState {
	bool valid;
	void* manager;
	DWORD queue_count;
	void* command_head;
	void* command_tail;
	DWORD command_count;
	void* second_head;
	void* second_tail;
	BYTE prepared;
	DWORD draw_counter;
	float origin[2];
	DWORD context_pending;
	void* camera;
	DWORD camera_kind;
	DWORD render_flag;
};

static const size_t th143_queue_count = 0xBC8200;

static const size_t th143_queue_command_head = 0xF48204;

static const size_t th143_queue_command_tail = 0xF48208;

static const size_t th143_queue_command_count = 0xF4820C;

static const size_t th143_queue_second_head = 0xFE8210;

static const size_t th143_queue_second_tail = 0xFE8214;

static const size_t th143_queue_prepared = 0xBC81A3;

static const size_t th143_queue_draw_counter = 0xCC;

static const size_t th143_queue_origin = 0xD0;

static const size_t th143_render_context_pending = 0xA00;

static Th143SpriteQueueState th143_queue_save() {
	Th143SpriteQueueState saved = {};
	saved.manager = *th143_sprite_manager;
	saved.camera = *th143_camera_current;
	saved.camera_kind = *th143_camera_kind;
	saved.render_flag = *th143_render_flag;
	saved.context_pending = *(DWORD*)((char*)th143_render_context + th143_render_context_pending);
	if (saved.manager == nullptr)
		return saved;

	const char* manager = (const char*)saved.manager;
	saved.valid = true;
	saved.queue_count = *(const DWORD*)(manager + th143_queue_count);
	saved.command_head = *(void* const*)(manager + th143_queue_command_head);
	saved.command_tail = *(void* const*)(manager + th143_queue_command_tail);
	saved.command_count = *(const DWORD*)(manager + th143_queue_command_count);
	saved.second_head = *(void* const*)(manager + th143_queue_second_head);
	saved.second_tail = *(void* const*)(manager + th143_queue_second_tail);
	saved.prepared = *(const BYTE*)(manager + th143_queue_prepared);
	saved.draw_counter = *(const DWORD*)(manager + th143_queue_draw_counter);
	saved.origin[0] = *(const float*)(manager + th143_queue_origin);
	saved.origin[1] = *(const float*)(manager + th143_queue_origin + sizeof(float));
	return saved;
}

static void th143_queue_restore(const Th143SpriteQueueState& saved) {
	*th143_camera_current = saved.camera;
	*th143_camera_kind = saved.camera_kind;
	*th143_render_flag = saved.render_flag;
	*(DWORD*)((char*)th143_render_context + th143_render_context_pending) = saved.context_pending;
	if (!saved.valid || *th143_sprite_manager != saved.manager)
		return;

	char* manager = (char*)saved.manager;
	*(DWORD*)(manager + th143_queue_count) = saved.queue_count;
	*(void**)(manager + th143_queue_command_head) = saved.command_head;
	*(void**)(manager + th143_queue_command_tail) = saved.command_tail;
	*(DWORD*)(manager + th143_queue_command_count) = saved.command_count;
	*(void**)(manager + th143_queue_second_head) = saved.second_head;
	*(void**)(manager + th143_queue_second_tail) = saved.second_tail;
	*(BYTE*)(manager + th143_queue_prepared) = saved.prepared;
	*(DWORD*)(manager + th143_queue_draw_counter) = saved.draw_counter;
	*(float*)(manager + th143_queue_origin) = saved.origin[0];
	*(float*)(manager + th143_queue_origin + sizeof(float)) = saved.origin[1];
}

void Th143FullRedraw::Render() {
	th143_capture_scene_state();
	th143_text.Save();
	th143_render_objects();
}

bool FullRedraw::CameraPass143(float t) {
	IDirect3DDevice9* device = d3d9_hooked_device();
	if (device == nullptr)
		return false;

	const Th143SpriteQueueState queue = th143_queue_save();

	// This is the same order as the scene block: flush the old queue, set up the scene
	// camera, then begin and fill a fresh queue.
	void* manager = *th143_sprite_manager;
	if (manager != nullptr)
		th143_draw_sprite_queue(manager);
	*th143_camera_current = th143_camera_object;
	th143_camera_setup(th143_camera_object);
	*th143_camera_kind = 2;

	device->BeginScene();
	th143_apply_scene_state(device);
	th143_reset_sprite_queue();
	*th143_render_flag = 0xFF;
	th143_prepare_render(th143_render_context);

	th143_text.Restore();
	th143_project(t);

	th143_render_objects();
	th143_restore_positions();

	if (manager != nullptr)
		th143_draw_sprite_queue(manager);
	device->SetTexture(0, nullptr);
	if (Config::THPGuiUpdateFunc != nullptr)
		Config::THPGuiUpdateFunc();
	else
		th143_draw_thprac_overlay();
	device->EndScene();

	th143_queue_restore(queue);
	th143_apply_scene_state(device);
	const HRESULT result = d3d9_present_bypassing_hooks();
	if (SUCCEEDED(result))
		overlay_mark_presentation();
	return SUCCEEDED(result);
}

// MainMenu_OnDraw (0x439AD6) advances the main menu fade while it draws the dimming rectangle:
// numFramesSinceActive at g_MainMenu+0x820C goes up while framesActive (+0x8210) is set and down
// after it is cleared. Every extra presentation runs the draw chain again, so without this the
// fade advances once per presentation instead of once per game frame. Put the counter back to the
// value the game's own draw started with, let the extra advance it to the same value that draw
// ended with, then restore that value.
static const unsigned int th6_main_menu_address = 0x006D46C0;

static const unsigned int th6_main_menu_fade_frames = 0x820C;

static const unsigned int th6_main_menu_frames_active = 0x8210;

int FullRedraw::BeginMenuFade6() {
    const int after = *(int*)(th6_main_menu_address + th6_main_menu_fade_frames);
    const unsigned int active = *(unsigned int*)(th6_main_menu_address + th6_main_menu_frames_active);
    int before = 0;
    if (active != 0)
        before = after > 0 ? after - 1 : 0;
    else if (after != 0)
        before = after + 1;
    *(int*)(th6_main_menu_address + th6_main_menu_fade_frames) = before;
    return after;
}

void FullRedraw::EndMenuFade6(int after) {
    *(int*)(th6_main_menu_address + th6_main_menu_fade_frames) = after;
}
