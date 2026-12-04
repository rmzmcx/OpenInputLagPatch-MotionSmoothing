// Touhou 12.8: Great Fairy Wars v1.00a

#include "patch_util.h"
#include "limiter.h"
#include "d3d9_hook.h"
#include "config.h"
#include "pixel_snapping.h"
#include "touhou128.h"

using namespace Touhou128;

CReplayManager** CReplayManager::InstancePtr = (CReplayManager**)0x004B8A84;

int __stdcall th128_window_update_hook(void* self) {
	Limiter::Tick();
	return CWindowManager__UpdateFast(self);
}

// Set by th128_install_bullet_pixel_snapping: 4 when the four frndint were replaced, -1 when a site
// did not match. Only the dump reads it.
static int th128_pixel_snapping_patched;

void th128_diag_dump() {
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

	// This game has no frame interpolation yet, so the dump carries only what it can answer: which
	// of the conditional sites the pixel-snapping patch reached.
	fprintf(file, "oilp diagnostics\n");
	fprintf(file, "pixel snapping: conditional bullet path %d, draw at 0x45E920 holds %02X, "
				  "floor call at 0x45F25D holds %02X\n",
		th128_pixel_snapping_patched,
		*(unsigned char*)0x0045E920, *(unsigned char*)0x0045F25D);

	fclose(file);
	printf("Wrote oilp_diag.txt\n");
}

// ---------------------------------------------------------------------------
// Bullet pixel snapping
// ---------------------------------------------------------------------------
//
// Two layers, as in th10 through th125. sub_45F110 builds the four vertices and calls the CRT's
// floor (0x48FDF0) twice - 0x45F25D for the left edge, 0x45F35D for the top edge, both preceded by
// fstp qword [esp] (DD 1C 24) - and sub_45E920 then rounds what came out, with the four frndint at
// 0x45E9C9, 0x45E9D7, 0x45E9E5 and 0x45E9F3, each followed by an fsub 0.5 and gated on test bl, 1.
//
// The draw function's flag is cleared only for bullet VMs, so its original four frndint still
// round every other sprite. The two calls to the CRT's floor in sub_45F110 are also conditional:
// a bullet keeps the fractional edge, while every other sprite reaches the original floor.
//
// No copy of the sprite: bullet.anm's main atlas is A8R8G8B8 with an 8-bit antialiased edge.
static bool th128_vm_is_bullet(void* vm) {
	unsigned char* manager = *(unsigned char**)0x004B8930;
	return pixel_snapping_vm_in_pool(vm, manager, 0x64, 0x11B8, 2001);
}

static __declspec(naked) void th128_floor_hook() {
	__asm {
		push eax
		push ecx
		push edx
		mov eax, esi
		push eax
		call th128_vm_is_bullet
		add esp, 4
		test al, al
		pop edx
		pop ecx
		pop eax
		jne bullet
		push 0048FDF0h
		ret
	bullet:
		fld qword ptr [esp + 4]
		ret
	}
}

static __declspec(naked) void th128_draw_hook() {
	__asm {
		push eax
		push ecx
		push edx
		push eax
		call th128_vm_is_bullet
		add esp, 4
		test al, al
		pop edx
		pop ecx
		pop eax
		je original
		and byte ptr [esp + 4], 0FEh
	original:
		push ebp
		mov ebp, esp
		fld dword ptr ds:[004DAF28h]
		push 0045E929h
		ret
	}
}

static void th128_install_bullet_pixel_snapping() {
	static const unsigned int floor_sites[] = { 0x0045F25D, 0x0045F35D };
	static const unsigned int draw = 0x0045E920;
	static const BYTE draw_expected[] = { 0x55, 0x8B, 0xEC, 0xD9, 0x05, 0x28, 0xAF, 0x4D, 0x00 };
	th128_pixel_snapping_patched = -1;
	for (unsigned int i = 0; i < 2; i++) {
		const BYTE* site = (const BYTE*)floor_sites[i];
		if (site[0] != 0xE8 || *(const DWORD*)(site + 1) != 0x0048FDF0 - floor_sites[i] - 5) {
			printf("th128 floor call at 0x%08X doesn't look like a known one, skipping!\n", floor_sites[i]);
			return;
		}
	}
	if (memcmp((const void*)draw, draw_expected, sizeof(draw_expected)) != 0) {
		printf("th128 sprite draw entry at 0x%08X doesn't look like the known one, skipping!\n", draw);
		return;
	}
	for (unsigned int i = 0; i < 2; i++) {
		patch_call(floor_sites[i], th128_floor_hook);
	}
	patch_jmp(draw, th128_draw_hook);
	BYTE nops[4] = { 0x90, 0x90, 0x90, 0x90 };
	patch_bytes(draw + 5, nops, sizeof(nops));
	printf("th128 bullets keep their fractional position; other sprites keep the game's rounding\n");
	th128_pixel_snapping_patched = 1;
}

void th128_install_patches() {
	{
		// Skip the original frame limiter
		BYTE patch[] = { 0xEB, 0x5B };
		patch_bytes(0x00454C14, patch, sizeof(patch));
	}
	{
		// Force fast input latency mode
		BYTE patch[] = { 0xEB };
		patch_bytes(0x00453D42, patch, sizeof(patch)); // Skip over automatic
		patch_bytes(0x00453D56, patch, sizeof(patch)); // Skip over normal
	}
	{
		// Hook window update
		patch_call(0x00453D72, th128_window_update_hook);
	}
	if (Config::D3D9Ex) {
		// Redirect Direct3DCreate9 call
		// IAT is being hooked, but thcrap also hooks Direct3DCreate9 in the same place
		// This should force our Direct3DCreate9 hook to be loaded no matter what
		patch_call(0x00453B8B, Direct3DCreate9_hook);

		// Extra NOP is needed because we're replacing a FF 15 call, which is 6 bytes long
		BYTE patch[] = { 0x90 };
		patch_bytes(0x00453B90, patch, sizeof(patch));
	}
	if (Config::ReplaySpeedControl) {
		// Skip the original replay speed control stuff
		BYTE patch[] = { 0xEB };
		patch_bytes(0x0044204F, patch, sizeof(patch));
	}
	if (Config::FixBulletPixelSnapping)
		th128_install_bullet_pixel_snapping();
}

// PauseInf stays allocated for the game's lifetime; its state at +4 is zero while the pause
// screen is closed and sub_436740 opens it when the game's pause key is pressed.
static bool th128_paused() {
	unsigned char* pause = *(unsigned char**)0x004B8A7C;
	return pause != nullptr && *(int*)(pause + 4) != 0;
}

FPSTarget th128_replay_callback() {
	if (*CReplayManager::InstancePtr && (*CReplayManager::InstancePtr)->mode == 1) {
		if (th128_paused())
			return FPSTarget::Game;
		// TODO: Reverse engineer this struct instead of being lazy
		auto input = *(DWORD*)0x004DAFF8;
		if (input & InputState::Focus)
			return FPSTarget::ReplaySlow;
		else if (input & (InputState::Skip | InputState::Shoot))
			return FPSTarget::ReplaySkip;
	}
	return FPSTarget::Game;
}
