// Touhou 12.8: Great Fairy Wars v1.00a

#include "patch_util.h"
#include "limiter.h"
#include "d3d9_hook.h"
#include "config.h"
#include "pixel_snapping.h"
#include "overlay.h"
#include "frame_interpolation/interpolation_diag.h"
#include "frame_interpolation/player_interpolation.h"
#include "frame_interpolation/projectile_motion.h"
#include "frame_interpolation/sprite_motion.h"
#include "frame_interpolation_method_A/game_specific.h"
#include "touhou128_render.h"
#include "touhou128.h"

using namespace Touhou128;

static bool th128_paused();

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

static void th128_install_interpolation() {
	constexpr DWORD site = 0x454D32, flip = 0x454D96, fade = 0x4043B0;
	if (*(BYTE*)site != 0xE8 || site + 5 + *(DWORD*)(site + 1) != 0x468460 ||
		*(BYTE*)flip != 0xA1 || *(DWORD*)(flip + 1) != 0x4D2E70 ||
		*(WORD*)(flip + 17) != 0xD2FF ||
		*(WORD*)fade != 0x8D0F || fade + 6 + *(DWORD*)(fade + 2) != 0x4044BE) {
		printf("Skipping th128 interpolation: unexpected render, Present or fade site\n");
		return;
	}
	overlay_set_present_rate_follow_text(true);
	patch_jmp(fade, FullRedraw::Fade128);
	patch_call(site, FullRedraw::Render9);
	BYTE tail[14];
	memset(tail, 0x90, sizeof(tail));
	// The device reset path expects the zero left in ESI by the original call setup.
	tail[0] = 0x33;
	tail[1] = 0xF6;
	patch_call(flip, FullRedraw::PresentFrame9);
	patch_bytes(flip + 5, tail, sizeof(tail));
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
	th128_install_interpolation();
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
		// Original replay input test at 0x442045.
		auto input = *(DWORD*)0x004DAFF8;
		if (input & InputState::Focus)
			return FPSTarget::ReplaySlow;
		else if (input & (InputState::Skip | InputState::Shoot))
			return FPSTarget::ReplaySkip;
	}
	return FPSTarget::Game;
}

namespace {
using namespace FrameInterpolation;

char* manager;
char* player;
char* bullets;
char* lasers;
const float* const timeScale = (float*)0x4B6F58;
const BYTE* const skipped = (BYTE*)0x4D304E;

SpriteSample focus[2], options[16], shots[512];
SpriteBatch<_countof(focus) + _countof(options) + _countof(shots)> sprites;
SavedPositions<2, 3> body;
SavedPositions<3, 3> movedBullets[2000];
LaserPosition movedLasers[256];
unsigned optionCount, shotCount, bulletCount, laserCount;
bool projectBody;

unsigned nextInput() {
	auto* replay = *CReplayManager::InstancePtr;
	if (!replay || replay->mode != 1)
		return PlayerInterpolation::PollWithoutState<0x230>(
			(int(__cdecl*)())0x468E20, (void*)0x4DAFF8);
	const char* base = (const char*)replay;
	const int stage = *(const int*)(base + 940);
	if (stage < 0 || stage >= 17)
		return 0;
	return PlayerInterpolation::ReplayRecord(base + 316 + 36 * stage);
}

PlayerInterpolation::Step predictPlayer() {
	using namespace PlayerInterpolation;
	if (*(int*)(player + 0xF78) != 1)
		return {};
	auto controls = StandardControls(nextInput(), InputState::Focus);
	char* hud = *(char**)0x4B8948;
	controls.focus = hud && *(int*)(hud + 0xC0) && *(int*)(player + 0xF98) >= 4 &&
		(controls.focus || *(int*)(player + 0x43914) >= 12);
	auto* speed = (int*)(player + 0xEE0);
	auto step = FromSpeeds(controls.direction, controls.focus, speed[0], speed[1], speed[2], speed[3]);
	return ScaledStep(step, *(float*)(player + 0x87B0), *timeScale, body.saved[0]);
}

void measure(SpriteSample& sample, unsigned frame, DWORD id) {
	if (!id)
		return;
	// 0x467420 expects the ANM manager in EDX and the ID on the stack.
	char* vm = ((char*(__fastcall*)(void*, void*, DWORD))0x467420)(nullptr, manager, id);
	sprites.Track(sample, frame, vm, id, 0x464);
}

// Follow the six actual draw lists. Only the source position is projected,
// but the game also writes the rendered coordinates into its sprite VMs.
void advanceBullets(float step) {
	if (!bullets)
		return;
	for (unsigned layer = 0; layer < 6; ++layer) {
		char* bullet = *(char**)(bullets + 0x14 + 4 * layer);
		for (unsigned n = 0; bullet && n < _countof(movedBullets); ++n, bullet = *(char**)(bullet + 0xA30)) {
			const DWORD offset = DWORD(bullet) - DWORD(bullets) - 0x64;
			if (offset % 0x11B8 || offset / 0x11B8 >= _countof(movedBullets))
				break;
			// 0x40ED2A retires a frozen bullet through 0x407FB0. The ice
			// has its own sprite and the retired slot may still contain velocity.
			const auto state = *(unsigned short*)(bullet + 0xA2A);
			if (!state || (*bullet & 8))
				continue;
			const float factor = BulletStepFactor(state, *(int*)(bullet + 0x1188));
			if (!factor)
				continue;
			if (bulletCount == _countof(movedBullets))
				return;
			auto& saved = movedBullets[bulletCount++];
			saved.address[0] = (float*)(bullet + 0x9D8);
			saved.address[1] = (float*)(bullet + 0x460);
			saved.address[2] = (float*)(bullet + 0x948);
			saved.Capture();
			AdvancePosition(saved.address[0], (float*)(bullet + 0x9E4), step * factor);
		}
	}
}

void advanceLasers(float step) {
	if (!lasers)
		return;
	char* laser = *(char**)(lasers + 0x18);
	for (unsigned i = 0; laser && i < _countof(movedLasers); ++i, laser = *(char**)(laser + 8)) {
		const DWORD type = *(DWORD*)laser;
		if (*(int*)(laser + 0xC) == 1 || (type != 0x4A2C1C && type != 0x4A2CEC))
			continue;
		auto& saved = movedLasers[laserCount++];
		saved.Capture((float*)(laser + 0x50));
		const float speed = *(float*)(laser + 0x74);
		if (type == 0x4A2C1C)
			saved.Line(step, speed, *(float*)(laser + 0x5D0), *(float*)(laser + 0x5D8), *(float*)(laser + 0x78));
		else
			saved.Infinite(step, (float*)(laser + 0x5CC), *(float*)(laser + 0x5DC), speed, *(float*)(laser + 0x5E0));
	}
}
}

void th128_capture_objects() {
	manager = *(char**)0x4D2E50;
	player = *(char**)0x4B8A80;
	bullets = *(char**)0x4B8930;
	lasers = *(char**)0x4B8A60;
}

bool th128_objects_current() {
	return manager && manager == *(char**)0x4D2E50 && player == *(char**)0x4B8A80 &&
		bullets == *(char**)0x4B8930 && lasers == *(char**)0x4B8A60;
}

void th128_measure_sprites(unsigned frame) {
	sprites.count = optionCount = shotCount = 0;
	projectBody = false;
	if (!player || th128_paused())
		return;
	projectBody = Config::InterpolatePlayerBody != FALSE;
	if (projectBody) {
		body.address[0] = (float*)(player + 0xECC);
		body.address[1] = (float*)(player + 0x478);
		body.address[2] = (float*)(player + 0x960);
		measure(focus[0], frame, *(DWORD*)(player + 0x87A8));
		measure(focus[1], frame, *(DWORD*)(player + 0x87AC));
		for (unsigned i = 0; i < 8; ++i) {
			char* option = player + 0x87B4 + i * 0xE4;
			if (!*(int*)option)
				continue;
			const auto before = sprites.count;
			measure(options[2 * i], frame, *(DWORD*)(option + 0xB0));
			measure(options[2 * i + 1], frame, *(DWORD*)(option + 0xB4));
			optionCount += sprites.count != before;
		}
	}
	if (Config::InterpolatePlayerShots) {
		for (unsigned i = 0; i < 256; ++i) {
			char* shot = player + 0xFA8 + i * 0x78;
			if (!*(int*)(shot + 0x48))
				continue;
			const auto before = sprites.count;
			measure(shots[2 * i], frame, *(DWORD*)(shot + 0x4C));
			measure(shots[2 * i + 1], frame, *(DWORD*)(shot + 0x50));
			shotCount += sprites.count != before;
		}
	}
}

void th128_project(float t) {
	bulletCount = laserCount = 0;
	if (projectBody) {
		body.Capture();
		const auto step = predictPlayer();
		body.address[0][0] += t * step.x;
		body.address[0][1] += t * step.y;
	}
	sprites.Apply(t);
	char* game = *(char**)0x4B8954;
	const DWORD flags = game ? *(DWORD*)(game + 0x60) : 0;
	if (Config::InterpolateBulletsAndLasers && !th128_paused() && !(flags & 0x405)) {
		const float step = FrameInterpolation::ProjectileStep(t, *skipped, *timeScale, true);
		advanceBullets(step);
		if (!(flags & 2))
			advanceLasers(step);
	}
	InterpolationDiag::Report(projectBody, optionCount, shotCount, bulletCount, laserCount);
}

void th128_restore_positions() {
	if (lasers == *(char**)0x4B8A60)
		for (unsigned i = laserCount; i; --i)
			movedLasers[i - 1].Restore();
	if (bullets == *(char**)0x4B8930)
		for (unsigned i = bulletCount; i; --i)
			movedBullets[i - 1].Restore();
	if (manager == *(char**)0x4D2E50)
		sprites.Restore();
	if (projectBody && player == *(char**)0x4B8A80)
		body.Restore();
}
