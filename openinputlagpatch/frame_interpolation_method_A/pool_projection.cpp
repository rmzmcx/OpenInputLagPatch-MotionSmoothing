#include <Windows.h>
#include <cstring>
#include "config.h"
#include "patch_util.h"
#include "overlay.h"
#include "tool_state.h"
#include "d3d9_hook.h"
#include "game_specific.h"
#include "pool_projection.h"
#include "frame_interpolation/interpolation_manager.h"
#include "frame_interpolation/sprite_motion.h"
#include "frame_interpolation/player_interpolation.h"

namespace PoolProjection {
namespace {
struct Layout {
	DWORD device, manager, player, bullets;
	unsigned body, bodyCopy, secondBodyCopy, focus, options, optionCount;
	unsigned shots, shotSize, live, shotId, shotSprites, vmPosition;
	unsigned pool, stride, lists, next, position, copy, secondCopy;
	DWORD lasers, line, infinite;
	unsigned head, origin;
};

constexpr Layout fairy = {
	0x4D2E70, 0x4D2E50, 0x4B8A80, 0x4B8930,
	0xECC, 0x478, 0x960, 0x87A8, 0x87B4, 8,
	0xFA8, 0x78, 0x48, 0x4C, 2, 0x464,
	0x64, 0x11B8, 0x14, 0xA30, 0x9D8, 0x460, 0x948,
	0x4B8A60, 0x4A2C1C, 0x4A2CEC, 0x18, 0x50
};
constexpr Layout violet = {
	0x4B3B18, 0x4ED88C, 0x4B5654, 0x4B550C,
	0x60C, 0x5F0, 0, 0x165A8, 0x65C, 12,
	0x110C, 0xC0, 0x8C, 8, 1, 0x5E0,
	0x9C, 0xE8C, 0x10, 0x680, 0x628, 0x608, 0,
	0x4B5638, 0x49C9CC, 0x49C960, 0x14, 0x54
};
const Layout* active;
bool captured;
bool (*isPaused)();

struct Point { float x, y; };
struct Slot {
	FrameInterpolation::SpriteMotion motion;
	DWORD id;
};
struct Move {
	Point* position;
	Point original, delta;
	Point* copies[2];
	Point saved[2];
};

constexpr unsigned poolSize = 2001;
Slot body, options[24], shots[512], focus[2], bullets[2 * poolSize];
Slot origins[512], shapes[512];
Move moves[1 + 24 + 512 + 2 + 2 * poolSize + 2 * 512];
unsigned frame = 1, count;
unsigned bodyCount, optionCount, shotCount, bulletCount, laserCount;
unsigned playerEnd, bulletEnd;
char *manager, *player, *pool, *laserManager;

char* object(DWORD address) { return *(char**)address; }

bool track(Slot& slot, char* owner, DWORD id, unsigned offset, float limit,
	unsigned first = 0, unsigned second = 0) {
	auto& motion = slot.motion;
	if (motion.frame == frame)
		return false;
	auto* pos = (Point*)(owner + offset);
	if (motion.sprite != owner || slot.id != id) {
		motion.sprite = owner;
		motion.frame = frame;
		slot.id = id;
	}
	motion.Measure(frame, pos->x, pos->y, limit);
	if (&slot != &body && motion.delta_x == 0 && motion.delta_y == 0)
		return false;
	auto& move = moves[count++];
	move.position = pos;
	move.original = *pos;
	move.delta = { motion.delta_x, motion.delta_y };
	move.copies[0] = first ? (Point*)(owner + first) : nullptr;
	move.copies[1] = second ? (Point*)(owner + second) : nullptr;
	return true;
}

bool sprite(Slot& slot, DWORD id) {
	if (!id)
		return false;
	// th128 takes its manager in EDX, th165 in ECX. Both pop the ID.
	char* vm = active == &fairy
		? ((char*(__fastcall*)(void*, void*, DWORD))0x467420)(nullptr, manager, id)
		: ((char*(__thiscall*)(void*, DWORD))0x4752F0)(manager, id);
	return vm && track(slot, vm, id, active->vmPosition, 48);
}

// Replay uses a six-byte record. Read the next input without advancing
// either the gameplay cursor or the separate RNG cursor.
unsigned input(bool fairyGame) {
	char* replay = object(fairyGame ? 0x4B8A84 : 0x4B565C);
	if (!replay || *(int*)(replay + (fairyGame ? 0x10 : 0xC)) != 1) {
		using Poll = int(__cdecl*)();
		return fairyGame
			? PlayerInterpolation::PollWithoutState<0x230>((Poll)0x468E20, (void*)0x4DAFF8)
			: PlayerInterpolation::PollWithoutState<0x330>((Poll)0x4019C0, (void*)0x4B0FF0);
	}
	const int stage = *(int*)(replay + (fairyGame ? 940 : 112));
	if (stage < 0 || (fairyGame && stage >= 17))
		return 0;
	char* record = replay + (fairyGame ? 316 + 36 * stage : 60);
	auto* cursor = *(unsigned short**)record;
	char* header = *(char**)(record + 12);
	const int index = *(int*)(record + 16);
	if (!cursor || !header || index < 0 || index >= *(int*)(header + 4))
		return 0;
	return cursor[0] == 0xFFFF && cursor[1] == 0xFFFF && cursor[2] == 0xFFFF ? 0 : cursor[0];
}

void predictBody(Move& move) {
	const bool fairyGame = active == &fairy;
	move.delta = {};
	if (*(int*)(player + (fairyGame ? 0xF78 : 0x165A4)) != 1)
		return;
	if (!fairyGame) {
		char* game = object(0x4B552C);
		if (!game || (game[0x84] & 2) || *(int*)(player + 92092) == 1)
			return;
	}
	auto controls = PlayerInterpolation::StandardControls(input(fairyGame), 8);
	char* hud = object(fairyGame ? 0x4B8948 : 0x4B551C);
	controls.focus = hud && *(int*)(hud + (fairyGame ? 192 : 436)) &&
		*(int*)(player + (fairyGame ? 3992 : 1592)) >= 4 &&
		(controls.focus || (fairyGame && *(int*)(player + 276756) >= 12));
	auto* speed = (int*)(player + (fairyGame ? 0xEE0 : 0x16650));
	auto step = PlayerInterpolation::FromSpeeds(controls.direction, controls.focus,
		speed[0], speed[1], speed[2], speed[3]);
	if (!fairyGame) {
		step.x += int(*(float*)(player + 91792) * 128);
		step.y += int(*(float*)(player + 91796) * 128);
		if (player[0x1689C] & 2) {
			step.x = float(int(step.x * 0.33f));
			step.y = float(int(step.y * 0.33f));
		}
	}
	const float scale = *(float*)(player + (fairyGame ? 0x87B0 : 0x1668C));
	const float rate = *(float*)(fairyGame ? 0x4B6F58 : 0x4B39D0);
	step.x = int(int(step.x * scale) * rate) / 128.0f;
	step.y = int(int(step.y * scale) * rate) / 128.0f;
	PlayerInterpolation::ClampStep(move.original.x, move.original.y, -184, 184, 32, 432, &step);
	move.delta = { step.x, step.y };
}

void measurePlayer(const Layout& l) {
	if (!player)
		return;
	if (Config::InterpolatePlayerBody) {
		bodyCount = track(body, player, 0, l.body, 12, l.bodyCopy, l.secondBodyCopy);
		sprite(focus[0], *(DWORD*)(player + l.focus));
		sprite(focus[1], *(DWORD*)(player + l.focus + 4));
		for (unsigned i = 0; i < l.optionCount; ++i) {
			char* option = player + l.options + i * 0xE4;
			if (!*(int*)option)
				continue;
			const auto before = count;
			for (unsigned j = 0; j < 2; ++j)
				sprite(options[i * 2 + j], *(DWORD*)(option + 0xB0 + 4 * j));
			optionCount += count != before;
		}
	}
	if (Config::InterpolatePlayerShots) {
		for (unsigned i = 0; i < 256; ++i) {
			char* shot = player + l.shots + i * l.shotSize;
			if (!*(int*)(shot + l.live))
				continue;
			const auto before = count;
			for (unsigned j = 0; j < l.shotSprites; ++j)
				sprite(shots[i * 2 + j], *(DWORD*)(shot + l.shotId + 4 * j));
			shotCount += count != before;
		}
	}
}

void measureBullets(const Layout& l) {
	if (!pool || !Config::InterpolateBulletsAndLasers)
		return;
	// Follow the six lists used by the draw callback, not every allocated VM.
	// A frozen bullet can retain a nonzero velocity throughout the freeze.
	const unsigned capacity = &l == &fairy ? poolSize : 2 * poolSize;
	for (unsigned layer = 0; layer < 6; ++layer) {
		char* bullet = *(char**)(pool + l.lists + 4 * layer);
		while (bullet) {
			const auto offset = DWORD(bullet) - DWORD(pool) - l.pool;
			const auto index = offset / l.stride;
			if (index >= capacity || offset % l.stride || bullets[index].motion.frame == frame)
				break;
			bulletCount += track(bullets[index], bullet, 0, l.position, 48, l.copy, l.secondCopy);
			bullet = *(char**)(bullet + l.next);
		}
	}
}

void measureLasers(const Layout& l) {
	if (!laserManager || !Config::InterpolateBulletsAndLasers)
		return;
	const unsigned capacity = &l == &fairy ? 256 : 512;
	char* laser = *(char**)(laserManager + l.head);
	for (unsigned i = 0; laser && i < capacity; ++i, laser = *(char**)(laser + 8)) {
		// Curves and beams have different geometry. Only Line and Infinite
		// share this origin followed by the angle/length pair.
		const DWORD type = *(DWORD*)laser;
		if (type != l.line && type != l.infinite)
			continue;
		const DWORD id = *(DWORD*)(laser + 0x80);
		const unsigned index = id % _countof(origins);
		const auto before = count;
		track(origins[index], laser, id, l.origin, 48);
		if (track(shapes[index], laser, id, l.origin + 0x18, 48)) {
			auto& shape = moves[count - 1];
			if (shape.delta.x > 0.5f || shape.delta.x < -0.5f)
				shape.delta.x = 0;
			if (shape.original.y + shape.delta.y < 0)
				shape.delta.y = -shape.original.y;
		}
		laserCount += before != count;
	}
}

bool ready() {
	return manager && manager == object(active->manager) && player == object(active->player) &&
		pool == object(active->bullets) && laserManager == object(active->lasers);
}

void render() {
	captured = Limiter::InterpolationAllowed() && (Config::Interpolation || Config::InterpolationFPS);
	if (!captured) {
		((int(*)())(active == &fairy ? 0x468460 : 0x4013D0))();
		return;
	}
	manager = object(active->manager);
	player = object(active->player);
	pool = object(active->bullets);
	laserManager = object(active->lasers);
	FullRedraw::Render9();
}

HRESULT present() {
	auto* device = *(IDirect3DDevice9**)active->device;
	LARGE_INTEGER base;
	QueryPerformanceCounter(&base);
	const HRESULT result = d3d9_present_frame(device);
	overlay_mark_presentation();
	Limiter::MarkFrameWorkEnd();
	ToolState::WatchFrameDrawn();

	++frame;
	count = bodyCount = optionCount = shotCount = bulletCount = laserCount = 0;
	const bool eligible = captured && SUCCEEDED(result) && ready() && Limiter::InterpolationAllowed() &&
		(Config::Interpolation || Config::InterpolationFPS);
	captured = false;
	if (eligible && !isPaused()) {
		measurePlayer(*active);
		playerEnd = count;
		measureBullets(*active);
		bulletEnd = count;
		measureLasers(*active);
	}
	FrameInterpolation::Run(eligible, base, [device](float t) {
		using FrameInterpolation::Result;
		if (!ready() || device != *(IDirect3DDevice9**)active->device)
			return Result::Stop;
		return FullRedraw::Present9(t, device) ? Result::Presented : Result::Stop;
	});
	return result;
}

// Only the expired branch clears the draw flag. A repeat of an active fade
// skips the allocation but still executes the original flag and timer setup.
__declspec(naked) void fade128() {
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
__declspec(naked) void fade165() {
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

void install(const Layout& layout, DWORD site, DWORD draw, DWORD flip,
	DWORD fade, DWORD skip, void* guard) {
	// Install all three sites together. The original device reset and
	// screenshot paths on either side of Present still run exactly once.
	if (*(BYTE*)site != 0xE8 || site + 5 + *(DWORD*)(site + 1) != draw ||
		*(BYTE*)flip != 0xA1 || *(DWORD*)(flip + 1) != layout.device ||
		*(WORD*)(flip + 17) != (&layout == &fairy ? 0xD2FF : 0x4451) ||
		*(WORD*)fade != 0x8D0F || fade + 6 + *(DWORD*)(fade + 2) != skip) {
		printf("Skipping interpolation: unexpected render, Present or fade site\n");
		return;
	}
	active = &layout;
	overlay_set_present_rate_follow_text(true);
	patch_jmp(fade, guard);
	patch_call(site, (void*)render);
	BYTE tail[14];
	memset(tail, 0x90, sizeof(tail));
	if (active == &fairy) {
		// The reset path also uses the zero left in ESI by the argument setup.
		tail[0] = 0x33;
		tail[1] = 0xF6;
	}
	patch_call(flip, (void*)present);
	patch_bytes(flip + 5, tail, sizeof(tail));
}
}

void Install128(bool (*paused)()) {
	isPaused = paused;
	install(fairy, 0x454D32, 0x468460, 0x454D96, 0x4043B0, 0x4044BE, (void*)fade128);
}
void Install165(bool (*paused)()) {
	isPaused = paused;
	install(violet, 0x461088, 0x4013D0, 0x4610C3, 0x40A085, 0x40A1CC, (void*)fade165);
}

void Project(float t) {
	if (bodyCount)
		predictBody(moves[0]);
	for (unsigned i = 0; i < count; ++i) {
		auto& m = moves[i];
		for (int j = 0; j < 2; ++j)
			if (m.copies[j])
				m.saved[j] = *m.copies[j];
		*m.position = { m.original.x + t * m.delta.x, m.original.y + t * m.delta.y };
	}
	InterpolationDiag::Report(bodyCount, optionCount, shotCount, bulletCount, laserCount);
}

void Restore() {
	const bool samePlayer = player == object(active->player);
	const bool sameManager = manager == object(active->manager);
	const bool samePool = pool == object(active->bullets);
	const bool sameLasers = laserManager == object(active->lasers);
	for (unsigned i = count; i; --i) {
		if (!(i > bulletEnd ? sameLasers : i > playerEnd ? samePool :
			i > bodyCount ? sameManager : samePlayer))
			continue;
		auto& m = moves[i - 1];
		*m.position = m.original;
		for (int j = 0; j < 2; ++j)
			if (m.copies[j])
				*m.copies[j] = m.saved[j];
	}
}
}
