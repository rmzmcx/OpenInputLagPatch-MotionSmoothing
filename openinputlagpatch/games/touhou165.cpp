// Touhou 16.5: Violet Detector v1.00a

#include <stdio.h>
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
#include "touhou165_render.h"
#include "touhou165.h"

using namespace Touhou165;

static bool th165_paused();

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

static void th165_install_interpolation() {
	constexpr DWORD site = 0x461088, flip = 0x4610C3, fade = 0x40A085;
	if (*(BYTE*)site != 0xE8 || site + 5 + *(DWORD*)(site + 1) != 0x4013D0 ||
		*(BYTE*)flip != 0xA1 || *(DWORD*)(flip + 1) != 0x4B3B18 ||
		*(WORD*)(flip + 17) != 0x4451 ||
		*(WORD*)fade != 0x8D0F || fade + 6 + *(DWORD*)(fade + 2) != 0x40A1CC) {
		printf("Skipping th165 interpolation: unexpected render, Present or fade site\n");
		return;
	}
	overlay_set_present_rate_follow_text(true);
	patch_jmp(fade, FullRedraw::Fade165);
	patch_call(site, FullRedraw::Render9);
	BYTE tail[14];
	memset(tail, 0x90, sizeof(tail));
	patch_call(flip, FullRedraw::PresentFrame9);
	patch_bytes(flip + 5, tail, sizeof(tail));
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
	th165_install_interpolation();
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
		// Original replay input test at 0x450532.
		auto input = *(DWORD*)0x004B0FF0;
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
const float* const timeScale = (float*)0x4B39D0;
const BYTE* const skipped = (BYTE*)0x4B3D04;

SpriteSample focus[2], options[24], shots[256];
SpriteBatch<_countof(focus) + _countof(options) + _countof(shots)> sprites;
SavedPositions<2, 2> body;
SavedPositions<3, 2> movedBullets[4002];
LaserPosition movedLasers[512];
unsigned optionCount, shotCount, bulletCount, laserCount;
bool projectBody;

unsigned nextInput() {
	auto* replay = *CReplayManager::InstancePtr;
	if (!replay || replay->mode != 1)
		return PlayerInterpolation::PollWithoutState<0x330>(
			(int(__cdecl*)())0x4019C0, (void*)0x4B0FF0);
	const char* base = (const char*)replay;
	if (*(const int*)(base + 112) < 0)
		return 0;
	return PlayerInterpolation::ReplayRecord(base + 60);
}

PlayerInterpolation::Step predictPlayer() {
	using namespace PlayerInterpolation;
	if (*(int*)(player + 0x165A4) != 1)
		return {};
	char* game = *(char**)0x4B552C;
	if (!game || (game[0x84] & 2) || *(int*)(player + 0x167BC) == 1)
		return {};
	auto controls = StandardControls(nextInput(), InputState::Focus);
	char* hud = *(char**)0x4B551C;
	controls.focus = hud && *(int*)(hud + 0x1B4) && *(int*)(player + 0x638) >= 4 &&
		controls.focus;
	auto* speed = (int*)(player + 0x16650);
	auto step = FromSpeeds(controls.direction, controls.focus, speed[0], speed[1], speed[2], speed[3]);
	// Apply the camera slowdown after adding the game's fixed-point drift.
	step.x += int(*(float*)(player + 0x16690) * 128);
	step.y += int(*(float*)(player + 0x16694) * 128);
	if (player[0x1689C] & 2) {
		step.x = float(int(step.x * 0.33f));
		step.y = float(int(step.y * 0.33f));
	}
	return ScaledStep(step, *(float*)(player + 0x1668C), *timeScale, body.saved[0]);
}

void measure(SpriteSample& sample, unsigned frame, DWORD id) {
	if (!id)
		return;
	char* vm = ((char*(__thiscall*)(void*, DWORD))0x4752F0)(manager, id);
	sprites.Track(sample, frame, vm, id, 0x5E0);
}

// Follow the six actual draw lists. Only the source position is projected,
// but the game also writes the rendered coordinates into its sprite VMs.
void advanceBullets(float step, DWORD gameFlags) {
	if (!bullets)
		return;
	for (unsigned layer = 0; layer < 6; ++layer) {
		char* bullet = *(char**)(bullets + 0x10 + 4 * layer);
		for (unsigned n = 0; bullet && n < _countof(movedBullets); ++n, bullet = *(char**)(bullet + 0x680)) {
			const DWORD offset = DWORD(bullet) - DWORD(bullets) - 0x9C;
			if (offset % 0xE8C || offset / 0xE8C >= _countof(movedBullets))
				break;
			const auto state = *(unsigned short*)(bullet + 0xE54);
			const DWORD flags = *(DWORD*)(bullet + 0x20);
			// 0x410155 sends these slots to collision handling without motion.
			const int timer = *(int*)(bullet + 0xE5C);
			if ((flags & 0x100) && (state == 1 || (state == 2 && timer >= 8)))
				continue;
			// During a hold, state 5 still advances on its own timer.
			if ((flags & 0x208) || ((gameFlags & 2) && state != 5))
				continue;
			const float factor = BulletStepFactor(state, timer);
			if (!factor)
				continue;
			if (bulletCount == _countof(movedBullets))
				return;
			auto& saved = movedBullets[bulletCount++];
			saved.address[0] = (float*)(bullet + 0x628);
			saved.address[1] = (float*)(bullet + 0x608);
			saved.Capture();
			AdvancePosition(saved.address[0], (float*)(bullet + 0x634), step * factor);
			// 0x40F60C adds an independent velocity while this pattern is active.
			if (state == 1 && (*(DWORD*)(bullet + 0x670) & 0x80000) &&
				*(int*)(bullet + 0xC34) < *(int*)(bullet + 0xC64))
				AdvancePosition(saved.address[0], (float*)(bullet + 0xC58), step);
		}
	}
}

void advanceLasers(float step) {
	if (!lasers)
		return;
	char* laser = *(char**)(lasers + 0x14);
	for (unsigned i = 0; laser && i < _countof(movedLasers); ++i, laser = *(char**)(laser + 8)) {
		const DWORD type = *(DWORD*)laser;
		// 0x42C9CB dispatches cancellation instead of the movement callback.
		if (*(int*)(laser + 0x10) == 1 || (laser[0xC] & 8) ||
			(type != 0x49C9CC && type != 0x49C960))
			continue;
		auto& saved = movedLasers[laserCount++];
		saved.Capture((float*)(laser + 0x54));
		const float speed = *(float*)(laser + 0x78);
		if (type == 0x49C9CC)
			saved.Line(step, speed, *(float*)(laser + 0x5E4), *(float*)(laser + 0x5EC), *(float*)(laser + 0x7C));
		else
			saved.Infinite(step, (float*)(laser + 0x5E0), *(float*)(laser + 0x5F0), speed, *(float*)(laser + 0x5F4));
	}
}
}

void th165_capture_objects() {
	manager = *(char**)0x4ED88C;
	player = *(char**)0x4B5654;
	bullets = *(char**)0x4B550C;
	lasers = *(char**)0x4B5638;
}

bool th165_objects_current() {
	return manager && manager == *(char**)0x4ED88C && player == *(char**)0x4B5654 &&
		bullets == *(char**)0x4B550C && lasers == *(char**)0x4B5638;
}

void th165_measure_sprites(unsigned frame) {
	sprites.count = optionCount = shotCount = 0;
	projectBody = false;
	if (!player || th165_paused())
		return;
	projectBody = Config::InterpolatePlayerBody != FALSE;
	if (projectBody) {
		body.address[0] = (float*)(player + 0x60C);
		body.address[1] = (float*)(player + 0x5F0);
		measure(focus[0], frame, *(DWORD*)(player + 0x165A8));
		measure(focus[1], frame, *(DWORD*)(player + 0x165AC));
		for (unsigned i = 0; i < 12; ++i) {
			char* option = player + 0x65C + i * 0xE4;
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
			char* shot = player + 0x110C + i * 0xC0;
			if (!*(int*)(shot + 0x8C))
				continue;
			const auto before = sprites.count;
			measure(shots[i], frame, *(DWORD*)(shot + 8));
			shotCount += sprites.count != before;
		}
	}
}

void th165_project(float t) {
	bulletCount = laserCount = 0;
	if (projectBody) {
		body.Capture();
		const auto step = predictPlayer();
		body.address[0][0] += t * step.x;
		body.address[0][1] += t * step.y;
	}
	sprites.Apply(t);
	char* game = *(char**)0x4B552C;
	const DWORD flags = game ? *(DWORD*)(game + 0x84) : 0;
	if (Config::InterpolateBulletsAndLasers && !th165_paused() && !(flags & 0x405)) {
		const float step = FrameInterpolation::ProjectileStep(t, *skipped, *timeScale, true);
		advanceBullets(step, flags);
		if (!(flags & 2))
			advanceLasers(step);
	}
	InterpolationDiag::Report(projectBody, optionCount, shotCount, bulletCount, laserCount);
}

void th165_restore_positions() {
	if (lasers == *(char**)0x4B5638)
		for (unsigned i = laserCount; i; --i)
			movedLasers[i - 1].Restore();
	if (bullets == *(char**)0x4B550C)
		for (unsigned i = bulletCount; i; --i)
			movedBullets[i - 1].Restore();
	if (manager == *(char**)0x4ED88C)
		sprites.Restore();
	if (projectBody && player == *(char**)0x4B5654)
		body.Restore();
}
