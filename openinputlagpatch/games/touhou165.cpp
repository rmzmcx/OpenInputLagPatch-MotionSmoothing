// Touhou 16.5: Violet Detector v1.00a

#include <stdio.h>
#include "patch_util.h"
#include "limiter.h"
#include "d3d9_hook.h"
#include "config.h"
#include "pixel_snapping.h"
#include "touhou165.h"

using namespace Touhou165;

CReplayManager** CReplayManager::InstancePtr = (CReplayManager**)0x004B565C;

static unsigned int th165_window_update_calls;

int __fastcall th165_window_update_hook(void* self);

// Set by th165_install_bullet_pixel_snapping: 4 when the four frndint were replaced, -1 when a site
// did not match. Only the dump reads it.
static int th165_pixel_snapping_patched;

// ---------------------------------------------------------------------------
// Bullet pixel snapping
// ---------------------------------------------------------------------------
//
// sub_46B6C0 rounds a sprite's four quad vertices to whole pixels when bit 0 of its flags argument
// is set. The draw function's flag is cleared only for bullet VMs, so its original four frndint
// still round every other sprite.
//
// Like th13 through th19 this game has no second layer: the submit function builds the vertices
// itself from the sprite's own float position, and nothing on that path calls the CRT's floor.
//
// No copy of the sprite either: bullet.anm's atlases are all Format 1 (A8R8G8B8), whose 8-bit
// antialiased edge absorbs a sample that crosses the sprite rectangle.
static bool th165_vm_is_bullet(void* vm) {
	unsigned char* manager = *(unsigned char**)0x004B550C;
	return pixel_snapping_vm_in_pool(vm, manager, 0x9C, 0xE8C, 2001) ||
		pixel_snapping_vm_in_pool(vm, manager, 0x71B4E8, 0xE8C, 2001);
}

static __declspec(naked) void th165_draw_hook() {
	__asm {
		push eax
		push ecx
		push edx
		mov eax, dword ptr [esp + 16]
		push eax
		call th165_vm_is_bullet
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
		push 0046B6C6h
		ret
	}
}

static void th165_install_bullet_pixel_snapping() {
	static const unsigned int draw = 0x0046B6C0;
	static const BYTE draw_expected[] = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x14 };
	th165_pixel_snapping_patched = -1;
	if (memcmp((const void*)draw, draw_expected, sizeof(draw_expected)) != 0) {
		printf("th165 sprite draw entry at 0x%08X doesn't look like the known one, skipping!\n", draw);
		return;
	}
	patch_jmp(draw, th165_draw_hook);
	BYTE nop = 0x90;
	patch_bytes(draw + 5, &nop, 1);
	th165_pixel_snapping_patched = 1;
	printf("th165 bullets keep their fractional position; other sprites keep the game's rounding\n");
}

void th165_install_patches() {
	{
		// Skip the original frame limiter
		BYTE patch[] = { 0xEB, 0x51 };
		patch_bytes(0x00460FA7, patch, sizeof(patch));
	}
	{
		// Force fast input latency mode
		BYTE patch[] = { 0xE9, 0xE9, 0x01, 0x00, 0x00, 0x90 };
		patch_bytes(0x004602BD, patch, sizeof(patch));
	}
	{
		// Hook window update
		patch_call(0x004604B0, th165_window_update_hook);
	}
	if (Config::D3D9Ex) {
		// Redirect Direct3DCreate9 call
		// IAT is being hooked, but thcrap also hooks Direct3DCreate9 in the same place
		// This should force our Direct3DCreate9 hook to be loaded no matter what
		patch_call(0x00460037, Direct3DCreate9_hook);

		// Extra NOP is needed because we're replacing a FF 15 call, which is 6 bytes long
		BYTE patch[] = { 0x90 };
		patch_bytes(0x0046003C, patch, sizeof(patch));
	}
	if (Config::ReplaySpeedControl) {
		// Skip the original replay speed control stuff
		BYTE patch[] = { 0xEB };
		patch_bytes(0x0045053C, patch, sizeof(patch));
	}
	if (Config::FixBulletPixelSnapping)
		th165_install_bullet_pixel_snapping();
}

void th165_diag_dump() {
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

	// This game has no frame interpolation yet, so the dump carries what the patch itself can
	// answer: whether the window hook has run, whether a D3D9 device is being tracked, the rates the
	// limiter works with, and whether the rounding was dropped.
	fprintf(file, "oilp diagnostics\n");
	fprintf(file, "window update calls: %u\n", th165_window_update_calls);
	fprintf(file, "D3D9 device: %s\n", d3d9_hooked_device() != nullptr ? "created" : "not yet");
	fprintf(file, "logic frame rate: %.2f, configured presentation rate: %.2f\n",
		Limiter::game_fps, Limiter::PresentRate());
	fprintf(file, "pixel snapping: conditional bullet path %d, draw at 0x46B6C0 holds %02X\n",
		th165_pixel_snapping_patched, *(unsigned char*)0x0046B6C0);

	fclose(file);
	printf("Wrote oilp_diag.txt\n");
}

int __fastcall th165_window_update_hook(void* self) {
	++th165_window_update_calls;
	Limiter::Tick();
	return CWindowManager__UpdateFast(self);
}

// sub_43B680 runs the pause menu whenever the game thread's +0x2C8 state is nonzero.
static bool th165_paused() {
	unsigned char* game = *(unsigned char**)0x004B564C;
	return game != nullptr && *(int*)(game + 0x2C8) != 0;
}

FPSTarget th165_replay_callback() {
	if (*CReplayManager::InstancePtr && (*CReplayManager::InstancePtr)->mode == 1) {
		if (th165_paused())
			return FPSTarget::Game;
		// TODO: Reverse engineer this struct instead of being lazy
		auto input = *(DWORD*)0x004B0FF0;
		if (input & InputState::Focus)
			return FPSTarget::ReplaySlow;
		else if (input & (InputState::Skip | InputState::Shoot))
			return FPSTarget::ReplaySkip;
	}
	return FPSTarget::Game;
}
