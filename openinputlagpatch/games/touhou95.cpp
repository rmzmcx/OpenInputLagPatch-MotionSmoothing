// Touhou 9.5: Shoot the Bullet v1.02a

#include <stdio.h>
#include <string.h>
#include <Windows.h>
#include <TlHelp32.h>
#include "d3d8/d3d8.h"
#include "patch_util.h"
#include "limiter.h"
#include "frame_interpolation/interpolation_manager.h"
#include "d3d8_hook.h"
#include "tool_state.h"
#include "window_mode.h"
#include "config.h"
#include "touhou95.h"
#include "touhou95_render.h"
#include "frame_interpolation/player_interpolation.h"
#include "frame_interpolation/interpolation_diag.h"

using namespace Touhou95;

CReplayManager** CReplayManager::InstancePtr = (CReplayManager**)0x004C4E74;
static unsigned int th95_projected_bullet_count;
static unsigned int th95_projected_laser_count;
static unsigned int th95_projected_player_count;

// The game's draw pass uses globals rather than an argument: the window/render object is the
// object at 0x4C4670, AnmManager is the pointer at 0x4CA1B8, and the draw chain is the second
// chain in the object at 0x4BE3C8. Render calls the chain at 0x4208AE:
//
//     4208AE  mov ecx, offset unk_4BE3C8
//     4208B3  call sub_418DA0
//
// 418DA0 is a plain-ret thiscall function. Every draw callback reachable from it was checked for
// calls to the game's animation ticker, 43A600; none of them calls it. Repeating the chain therefore
// does not advance sprite scripts, game timers, input or random state.
unsigned char* th95_game_window = (unsigned char*)0x004C4670;
void** th95_anm_manager = (void**)0x004CA1B8;

IDirect3DDevice8* th95_device() {
    return *(IDirect3DDevice8**)0x004C4678;
}

static auto th95_game_present = (int(__cdecl*)())0x00420920;
static auto th95_fps_update = (void(__thiscall*)(void*))0x00424720;
bool th95_in_extra_draw;

static void __fastcall th95_fps_update_gate(void* self) {
    if (th95_in_extra_draw)
        return;
    th95_fps_update(self);
}

static void th95_store_measured_fps(unsigned char* window) {
    *(float*)(window + 0x79C) = Limiter::MeasuredFps();
}

// 0x4247A0 writes the frame rate the game measured over its 500ms window.
// Replace that value with the limiter's measured rate; the surrounding lag
// accounting and the FPS text path stay exactly where the game put them.
static __declspec(naked) void th95_fps_rate_hook() {
    __asm {
        fstp st(0)
        pushad
        mov eax, [ebp - 0x14]
        push eax
        call th95_store_measured_fps
        add esp, 4
        popad
        mov eax, 004247A6h
        jmp eax
    }
}

// ---------------------------------------------------------------------------
// Frame skeleton and the presentation boundary
// ---------------------------------------------------------------------------
//
// Render (420770) runs its calculation chain at 420811 and its draw condition at 420861. The draw
// block is 420876..4208EA:
//
//     420884  BeginScene
//     420890  ResetVertexBuffer
//     420895  fog state = 255
//     4208A4  DisableFog
//     4208AE  RunDrawChain
//     4208B9  FlushVertexBuffer
//     4208D0  SetTexture(0, NULL)
//     4208E4  EndScene
//
// 420920 is the game's whole presentation tail, not only the device call:
//
//     42093F  device->Present
//     42097C  421D00: consume the screenshot-texture request
//     420986  check the game's snapshot key in [0x4BE21E]
//     4209xx  write snapshot/th%03d.bmp
//
// 421D00 has exactly one caller, 420920. Its copy helpers 444620 and 444760 have exactly one caller,
// 421D00. The original 420920 therefore completes the shutter and photo buffer work before any
// extra drawing. The extra path never calls 420920, 421D00 or either copy helper.
//
// A frame is drawn from the state left by the calculation chain. The scene snapshot below is taken
// just before the game's own RunDrawChain and put back only inside a repeated draw. Input, timers,
// random state and photo scoring only run in the game's own frame. Enemy bullets and lasers receive
// the measured visual step between frames, and every changed field is restored after the repeat.
bool th95_drew_frame;
static bool th95_in_extra_presentation;
static unsigned int th95_extra_game_present_calls;
static unsigned int th95_photo_request_changes;
unsigned int th95_thprac_redraws;
static unsigned int th95_thprac_module_misses;
unsigned int th95_thprac_get_draw_signature_mismatches;
unsigned int th95_thprac_dx8_signature_mismatches;
unsigned int th95_thprac_dx9_signature_mismatches;
unsigned int th95_thprac_device_null;
unsigned int th95_thprac_draw_data_null;
static unsigned int th95_thprac_guireinit_count;
static unsigned int th95_thprac_guireinit_signature_mismatches;
static bool th95_thprac_guireinit_pending;
unsigned int th95_device_reset_count;
static void* th95_last_device_reset_caller;
static int th95_startup_chain_result;
static int th95_startup_chain_first_result;
static unsigned int th95_startup_chain_calls;
static unsigned int th95_startup_flags_before;
static unsigned int th95_startup_flags_after;
static unsigned int th95_startup_reset_flag_before;
static unsigned int th95_startup_reset_flag_after;
static int th95_last_window_update_result;
static unsigned int th95_window_update_nonzero;
static unsigned int th95_window_update_calls;

// Set by th95_install_bullet_pixel_snapping: 4 when the four frndint were replaced, -1 when a site
// did not match. Only the dump reads it.
static int th95_pixel_snapping_patched;

static bool th95_interpolation_install_attempted;

static void th95_bullets_advance(float t);
static void th95_bullets_undo();
static void th95_lasers_advance(float t);
static void th95_lasers_undo();
static void th95_player_advance(float t);
static void th95_player_undo();

// These two values are AnmManager's screenshot texture requests. 421D00 consumes them immediately
// after the game's Present. Drawing itself never consumes them, so a change around an extra pass
// would mean photo work had leaked into the repeat.
struct Th95PhotoRequestState {
    int first_request;       // AnmManager+0x0C
    int second_request;      // AnmManager+0x08
    unsigned short snapshot_input;
};

static Th95PhotoRequestState th95_photo_request_state() {
    Th95PhotoRequestState state = { -1, -1, *(unsigned short*)0x004BE21E };
    void* anm = th95_anm_manager != nullptr ? *th95_anm_manager : nullptr;
    if (anm != nullptr) {
        state.first_request = *(int*)((unsigned char*)anm + 0x0C);
        state.second_request = *(int*)((unsigned char*)anm + 0x08);
    }
    return state;
}

static bool th95_same_photo_request_state(const Th95PhotoRequestState& a,
                                          const Th95PhotoRequestState& b) {
    return a.first_request == b.first_request &&
           a.second_request == b.second_request &&
           a.snapshot_input == b.snapshot_input;
}

static bool th95_ready_to_draw() {
    return th95_device() != nullptr &&
           th95_anm_manager != nullptr && *th95_anm_manager != nullptr;
}

static int __cdecl th95_startup_chain_hook() {
    th95_startup_flags_before = *(unsigned int*)(th95_game_window + 0x444);
    th95_startup_reset_flag_before = *(unsigned int*)(th95_game_window + 0x654);
    th95_startup_chain_result = ((int(__cdecl*)())0x00423D60)();
    if (th95_startup_chain_calls == 0)
        th95_startup_chain_first_result = th95_startup_chain_result;
    ++th95_startup_chain_calls;
    th95_startup_flags_after = *(unsigned int*)(th95_game_window + 0x444);
    th95_startup_reset_flag_after = *(unsigned int*)(th95_game_window + 0x654);
    return th95_startup_chain_result;
}

// thprac's th095 module uses one hook, at 0x4208D6, for GameGuiBegin, the UI update, GameGuiEnd
// and GameGuiRender. Running that hook again would advance the tool's UI at presentation rate, while
// skipping it leaves the tool out of two of every three presentations and makes it flicker.
//
// thprac's ordinary th06-th08 modules have separate update and render hooks, so ToolState can set
// GameGuiProgress back to 2 and let their normal render hook draw the cached frame again. th095 has
// only one combined hook at 0x4208D6. Its GameGuiRender also calls ImGui::Render again, which is not
// valid for th095's attach path once the frame has been rendered, so only the cached DrawData is
// passed back to thprac's renderer. The C7 layout is:
//
//     +0x02A4C0  ImGui::GetDrawData()
//     DX8: +0x08CDB0 Check, +0x08D200 RenderDrawData, device at +0x4470C0
//     DX9: +0x089640 Check, +0x0898C0 RenderDrawData, device at +0x446F90
//
// The backend is selected from the device pointer that thprac has initialized. th095's current
// thprac-C7 build uses its DX9 backend behind the game's D3D8 wrapper, while other builds can use
// DX8, so checking the source's backend constant is not sufficient. These calls repeat drawing only:
// no GameGuiBegin, input, UI update, GameGuiEnd or ImGui::Render.
static bool th95_module_name_contains(const wchar_t* name, const wchar_t* needle) {
    for (unsigned int start = 0; name[start] != L'\0'; ++start) {
        unsigned int i = 0;
        for (; needle[i] != L'\0'; ++i) {
            wchar_t a = name[start + i];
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

// thprac is injected after the game has already started, so a failed lookup is retried rather than
// cached forever. The launcher can be built under several names; the module name is what the
// shared ToolState module finder uses as well.
unsigned char* th95_find_thprac_module() {
    static unsigned char* cached;
    static DWORD next_lookup;
    if (cached != nullptr)
        return cached;

    const DWORD now = GetTickCount();
    if (next_lookup != 0 && (LONG)(now - next_lookup) < 0)
        return nullptr;
    next_lookup = now + 1000;

    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, GetCurrentProcessId());
    if (snapshot == INVALID_HANDLE_VALUE) {
        ++th95_thprac_module_misses;
        return nullptr;
    }

    MODULEENTRY32W entry = {};
    entry.dwSize = sizeof(entry);
    if (Module32FirstW(snapshot, &entry)) {
        do {
            if (th95_module_name_contains(entry.szModule, L"thprac")) {
                cached = (unsigned char*)entry.hModule;
                break;
            }
        } while (Module32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);

    if (cached == nullptr)
        ++th95_thprac_module_misses;
    return cached;
}

// th08's thprac module reinitializes the tool at the game's device-recreation point. th095 has no
// equivalent thprac hook: both of its GUI-init hooks disable themselves after their first call, and
// THGuiCreate returns early whenever an ImGui context already exists. A windowed startup Reset would
// therefore leave thprac attached to stale backend state.
//
// C7's GameGuiInit is at VA 0x474390, i.e. RVA +0x074390 from its 0x400000 image base. Its call site
// for th095 passes impl 0, device address 0x4C4678, window address 0x4C45E8, input generation 2 and
// the two input-state addresses at 0x4BE21E/0x4BE21C. In this binary impl 0 selects the DX9 backend,
// which is also the backend the draw-only path above detects at runtime.
static bool th95_reinitialize_thprac_after_device_reset() {
    unsigned char* base = th95_find_thprac_module();
    if (base == nullptr)
        return false;

    // push ebp; mov ebp,esp; push -1; push SEH cookie
    if (base[0x074390] != 0x55 || base[0x074391] != 0x8B ||
        base[0x074392] != 0xEC || base[0x074393] != 0x6A ||
        base[0x074394] != 0xFF) {
        ++th95_thprac_guireinit_signature_mismatches;
        th95_thprac_guireinit_pending = false;
        return false;
    }

    auto game_gui_init =
        (void(__cdecl*)(int, int, int, int, int, int, int, int, float, float))(
            base + 0x074390);
    game_gui_init(0, 0x004C4678, 0x004C45E8, 2, 0x004BE21E, 0x004BE21C,
                  0, -1, 640.0f, 480.0f);
    ++th95_thprac_guireinit_count;
    th95_thprac_guireinit_pending = false;
    return true;
}

static void th95_on_device_reset(IDirect3DDevice8* device, void* caller) {
    (void)device;
    ++th95_device_reset_count;
    th95_last_device_reset_caller = caller;
    // Reset closes and replaces D3D resources while this call is still on the game's stack. The
    // th08 equivalent runs after the game's recreation routine has completed, so defer the GUI
    // setup to the next window update instead of calling into both render backends in this stack.
    th95_thprac_guireinit_pending = true;
}

// At first launch th095 benchmarks its present rate in sub_424050. OILP has already disabled the
// game's limiter and Sleep, so that benchmark sees more than 65fps, sets dword_4C4A9C, and makes
// WinMain destroy and recreate its first window before entering the forced-60 path. Set the same
// state before D3D device creation; OILP's limiter remains the pacing authority, so the benchmark
// and startup restart are unnecessary and skipping them avoids the visible flash.
static void th95_before_direct3d_create() {
    *(unsigned int*)0x004C4A9C = 1;
}

// Diagnostics. U writes oilp_diag.txt. The file uses the same 300-frame ring as the other games.
static const unsigned int th95_diag_frames_max = 300;
static const unsigned int th95_diag_presents_max = 8;
static unsigned int th95_extra_presentations;

struct Th95DiagFrame {
    LARGE_INTEGER base;
    unsigned int presents;
    unsigned int backbuffer_before;
    unsigned int backbuffer_after_game;
    unsigned int backbuffer_after_extras;
    LARGE_INTEGER present_time[th95_diag_presents_max];
};

static Th95DiagFrame th95_diag_frames[th95_diag_frames_max];
static unsigned int th95_diag_count;
static LARGE_INTEGER th95_diag_perf_freq;

static unsigned int th95_backbuffer_identity() {
    IDirect3DDevice8* device = th95_device();
    if (device == nullptr)
        return 0;
    IDirect3DSurface8* surface = nullptr;
    if (FAILED(device->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &surface)) ||
        surface == nullptr)
        return 0;
    const unsigned int identity = (unsigned int)(size_t)surface;
    surface->Release();
    return identity;
}

static const unsigned int th95_bullet_slots = 1600;
static const unsigned int th95_bullet_slot_size = 0x65C;
static const unsigned int th95_bullet_state_offset = 0x352;
static const unsigned int th95_bullet_next_offset = 0x358;
static const unsigned int th95_bullet_position_offset = 0x2D0;
static const unsigned int th95_bullet_angle_offset = 0x300;
static const unsigned int th95_bullet_layers = 6;
static const unsigned int th95_bullet_layer_heads_offset = 0x04;
static const unsigned int th95_bullet_count_offset = 0x27C5B4;

static unsigned int th95_count_bullet_chain(unsigned char* manager) {
    unsigned int count = 0;

    for (unsigned int layer = 0; layer < th95_bullet_layers; ++layer) {
        unsigned char* bullet =
            *(unsigned char**)(manager + th95_bullet_layer_heads_offset + layer * 4);
        while (bullet != nullptr && count < th95_bullet_slots) {
            ++count;
            bullet = *(unsigned char**)(bullet + th95_bullet_next_offset);
        }
    }
    return count;
}

static unsigned int th95_count_active_bullet_slots(unsigned char* manager) {
    unsigned int count = 0;
    for (unsigned int i = 0; i < th95_bullet_slots; ++i) {
        unsigned char* bullet = manager + 0x4C + (size_t)i * th95_bullet_slot_size;
        if (*(unsigned short*)(bullet + th95_bullet_state_offset) != 0)
            ++count;
    }
    return count;
}

// BulletInf::OnDraw is 4058C0 -> 405900. It walks the six layer chains and draws each bullet's
// Anm at bullet+4 from the world position at +0x2D0; 405900 also derives the sprite rotation from
// the angle at +0x300. Measuring those two values once per game frame covers every bullet state
// and custom mover without treating spawn states as ordinary velocity integration.
struct Th95BulletMotion {
    float position[3];
    float step[3];
    float angle;
    float angle_step;
    bool active;
};

static Th95BulletMotion th95_bullet_motion[th95_bullet_slots];
static unsigned int th95_bullets_in_play;
static unsigned int th95_bullets_projected;
static unsigned int th95_bullets_managers_say;

void th95_bullets_measure() {
    unsigned char* manager = *(unsigned char**)0x004BDD98;
    if (manager == nullptr) {
        memset(th95_bullet_motion, 0, sizeof(th95_bullet_motion));
        th95_bullets_in_play = 0;
        th95_bullets_projected = 0;
        th95_bullets_managers_say = 0;
        return;
    }

    unsigned int active = 0;
    for (unsigned int i = 0; i < th95_bullet_slots; ++i) {
        unsigned char* bullet = manager + 0x4C + (size_t)i * th95_bullet_slot_size;
        Th95BulletMotion& motion = th95_bullet_motion[i];
        if (*(unsigned short*)(bullet + th95_bullet_state_offset) == 0) {
            motion.active = false;
            continue;
        }

        ++active;
        const float* position = (const float*)(bullet + th95_bullet_position_offset);
        const float angle = *(float*)(bullet + th95_bullet_angle_offset);
        if (motion.active) {
            for (unsigned int axis = 0; axis < 3; ++axis) {
                const float delta = position[axis] - motion.position[axis];
                motion.step[axis] = delta > -48.0f && delta < 48.0f ? delta : 0.0f;
                motion.position[axis] = position[axis];
            }
            const float angle_delta = angle - motion.angle;
            motion.angle_step =
                angle_delta > -0.75f && angle_delta < 0.75f ? angle_delta : 0.0f;
            motion.angle = angle;
        } else {
            memset(motion.step, 0, sizeof(motion.step));
            motion.angle_step = 0.0f;
            memcpy(motion.position, position, sizeof(motion.position));
            motion.angle = angle;
            motion.active = true;
        }
    }

    th95_bullets_in_play = active;
    th95_bullets_projected = active;
    th95_bullets_managers_say = *(unsigned int*)(manager + th95_bullet_count_offset);
}

struct Th95ProjectedBullet {
    unsigned char* bullet;
    float position[3];
    float angle;
};

static Th95ProjectedBullet th95_projected_bullets[th95_bullet_slots];
static void th95_bullets_advance(float t) {
    unsigned char* manager = *(unsigned char**)0x004BDD98;
    th95_projected_bullet_count = 0;
    if (manager == nullptr)
        return;

    for (unsigned int i = 0; i < th95_bullet_slots; ++i) {
        Th95BulletMotion& motion = th95_bullet_motion[i];
        if (!motion.active)
            continue;

        unsigned char* bullet = manager + 0x4C + (size_t)i * th95_bullet_slot_size;
        float* position = (float*)(bullet + th95_bullet_position_offset);
        float* angle = (float*)(bullet + th95_bullet_angle_offset);
        Th95ProjectedBullet& projected =
            th95_projected_bullets[th95_projected_bullet_count++];
        projected.bullet = bullet;
        memcpy(projected.position, position, sizeof(projected.position));
        projected.angle = *angle;

        for (unsigned int axis = 0; axis < 3; ++axis)
            position[axis] += motion.step[axis] * t;
        *angle += motion.angle_step * t;
    }
}

static void th95_bullets_undo() {
    for (unsigned int i = 0; i < th95_projected_bullet_count; ++i) {
        const Th95ProjectedBullet& projected = th95_projected_bullets[i];
        memcpy((float*)(projected.bullet + th95_bullet_position_offset),
               projected.position, sizeof(projected.position));
        *(float*)(projected.bullet + th95_bullet_angle_offset) = projected.angle;
    }
    th95_projected_bullet_count = 0;
}

// LaserInf is the pointer at 0x4C45E0. 41DAB0 walks the list at manager+8 (next at node+8) and
// calls each laser's draw virtual. The two concrete vtables built by 41DE50/41DD80 are 0x4958E4
// and 0x495904. Their draw virtuals (41E6D0 and 41F990) read the position at +0x1C, angle at
// +0x34 and the Anm scale fields written by the update at +0xA8/+0xAC or +0xC8/+0xCC.
// 41DFA0 uses a different virtual for scoring collision, so no collision code runs here.
static const unsigned int th95_laser_count = 256;
static const unsigned int th95_laser_next_offset = 0x08;
static const unsigned int th95_laser_position_offset = 0x1C;
static const unsigned int th95_laser_angle_offset = 0x34;
static const unsigned int th95_laser_manager_count_offset = 0x54;
static const DWORD th95_laser_vtable_type_2 = 0x004958E4;
static const DWORD th95_laser_vtable_type_3 = 0x00495904;
static const unsigned int th95_laser_type_2_scale_offset = 0xA8;
static const unsigned int th95_laser_type_3_scale_offset = 0xC8;

struct Th95LaserMotion {
    unsigned char* laser;
    DWORD vtable;
    unsigned int generation;
    float position[3];
    float angle;
    float scale[2];
    float step[6];
};

static Th95LaserMotion th95_laser_motion[th95_laser_count];
static unsigned int th95_laser_generation;
static unsigned int th95_lasers_in_play;
static unsigned int th95_lasers_projected;
static unsigned int th95_lasers_managers_say;

static unsigned int th95_laser_scale_offset(DWORD vtable) {
    if (vtable == th95_laser_vtable_type_2)
        return th95_laser_type_2_scale_offset;
    if (vtable == th95_laser_vtable_type_3)
        return th95_laser_type_3_scale_offset;
    return 0;
}

static Th95LaserMotion* th95_find_laser_motion(unsigned char* laser) {
    Th95LaserMotion* reusable = nullptr;
    for (unsigned int i = 0; i < th95_laser_count; ++i) {
        Th95LaserMotion& motion = th95_laser_motion[i];
        if (motion.laser == laser)
            return &motion;
        if (motion.generation != th95_laser_generation &&
            (reusable == nullptr || motion.generation < reusable->generation)) {
            reusable = &motion;
        }
    }
    return reusable;
}

void th95_lasers_measure() {
    unsigned char* manager = *(unsigned char**)0x004C45E0;
    ++th95_laser_generation;
    if (th95_laser_generation == 0)
        th95_laser_generation = 1;

    unsigned int count = 0;
    unsigned int projected = 0;
    if (manager != nullptr) {
        for (unsigned char* laser = *(unsigned char**)(manager + th95_laser_next_offset);
             laser != nullptr && count < th95_laser_count;
             laser = *(unsigned char**)(laser + th95_laser_next_offset)) {
            ++count;
            const DWORD vtable = *(DWORD*)laser;
            const unsigned int scale_offset = th95_laser_scale_offset(vtable);
            if (scale_offset == 0)
                continue;

            Th95LaserMotion* motion = th95_find_laser_motion(laser);
            if (motion == nullptr)
                continue;

            const float* position = (const float*)(laser + th95_laser_position_offset);
            const float angle = *(float*)(laser + th95_laser_angle_offset);
            const float* scale = (const float*)(laser + scale_offset);
            if (motion->laser == laser && motion->vtable == vtable &&
                motion->generation + 1 == th95_laser_generation) {
                for (unsigned int axis = 0; axis < 3; ++axis) {
                    const float delta = position[axis] - motion->position[axis];
                    motion->step[axis] =
                        delta > -48.0f && delta < 48.0f ? delta : 0.0f;
                }
                const float angle_delta = angle - motion->angle;
                motion->step[3] =
                    angle_delta > -0.75f && angle_delta < 0.75f ? angle_delta : 0.0f;
                for (unsigned int axis = 0; axis < 2; ++axis) {
                    const float delta = scale[axis] - motion->scale[axis];
                    motion->step[4 + axis] =
                        delta > -64.0f && delta < 64.0f ? delta : 0.0f;
                }
            } else {
                memset(motion->step, 0, sizeof(motion->step));
            }

            motion->laser = laser;
            motion->vtable = vtable;
            motion->generation = th95_laser_generation;
            memcpy(motion->position, position, sizeof(motion->position));
            motion->angle = angle;
            memcpy(motion->scale, scale, sizeof(motion->scale));
            ++projected;
        }
    }

    th95_lasers_in_play = count;
    th95_lasers_projected = projected;
    th95_lasers_managers_say =
        manager != nullptr ? *(unsigned int*)(manager + th95_laser_manager_count_offset) : 0;
}

struct Th95ProjectedLaser {
    unsigned char* laser;
    unsigned int scale_offset;
    float position[3];
    float angle;
    float scale[2];
};

static Th95ProjectedLaser th95_projected_lasers[th95_laser_count];
static void th95_lasers_advance(float t) {
    unsigned char* manager = *(unsigned char**)0x004C45E0;
    th95_projected_laser_count = 0;
    if (manager == nullptr)
        return;

    for (unsigned char* laser = *(unsigned char**)(manager + th95_laser_next_offset);
         laser != nullptr && th95_projected_laser_count < th95_laser_count;
         laser = *(unsigned char**)(laser + th95_laser_next_offset)) {
        Th95LaserMotion* motion = th95_find_laser_motion(laser);
        if (motion == nullptr || motion->generation != th95_laser_generation)
            continue;

        const unsigned int scale_offset = th95_laser_scale_offset(motion->vtable);
        if (scale_offset == 0)
            continue;

        float* position = (float*)(laser + th95_laser_position_offset);
        float* angle = (float*)(laser + th95_laser_angle_offset);
        float* scale = (float*)(laser + scale_offset);
        Th95ProjectedLaser& projected =
            th95_projected_lasers[th95_projected_laser_count++];
        projected.laser = laser;
        projected.scale_offset = scale_offset;
        memcpy(projected.position, position, sizeof(projected.position));
        projected.angle = *angle;
        memcpy(projected.scale, scale, sizeof(projected.scale));

        for (unsigned int axis = 0; axis < 3; ++axis)
            position[axis] += motion->step[axis] * t;
        *angle += motion->step[3] * t;
        for (unsigned int axis = 0; axis < 2; ++axis)
            scale[axis] += motion->step[4 + axis] * t;
    }
}

static void th95_lasers_undo() {
    for (unsigned int i = 0; i < th95_projected_laser_count; ++i) {
        const Th95ProjectedLaser& projected = th95_projected_lasers[i];
        memcpy((float*)(projected.laser + th95_laser_position_offset),
               projected.position, sizeof(projected.position));
        *(float*)(projected.laser + th95_laser_angle_offset) = projected.angle;
        memcpy((float*)(projected.laser + projected.scale_offset),
               projected.scale, sizeof(projected.scale));
    }
    th95_projected_laser_count = 0;
}

// PlayerInf::OnDrawHighPrio is 430110. It copies the Float3 at +0x1E30 into the player.anm VM
// screen position at +0x15C and draws the VM at +8. Player callback 430240 calls 4340F0 on the
// camera subobject at +0x1E3C, which draws the four child VMs at +0x3C/+0x308/
// +0x5D4/+0x8A0 and its animation handles. 430AB0 keeps those children coherent with these five
// positions: the main point at +0x1E30, the child anchor at +0x1E40, the copied target at
// +0x29B0, and the two camera/focus points at +0x2A00/+0x2A0C. Measuring all five keeps the
// self and its followers together without advancing any Anm script or touching the photo frame.
static const unsigned int th95_player_motion_points = 5;
static const unsigned int th95_player_motion_offsets[th95_player_motion_points] = {
    0x1E30,
    0x1E40,
    0x29B0,
    0x2A00,
    0x2A0C,
};

static float th95_player_motion_position[th95_player_motion_points][3];
static float th95_player_motion_step[th95_player_motion_points][3];
static bool th95_player_motion_ready;
static bool th95_player_motion_active;
static float th95_player_delta_x;
static float th95_player_delta_y;

void th95_player_measure() {
    unsigned char* player = *(unsigned char**)0x004C4E70;
    th95_player_motion_active = false;
    th95_player_delta_x = 0.0f;
    th95_player_delta_y = 0.0f;
    if (player == nullptr) {
        th95_player_motion_ready = false;
        return;
    }

    for (unsigned int point = 0; point < th95_player_motion_points; ++point) {
        const float* position =
            (const float*)(player + th95_player_motion_offsets[point]);
        if (th95_player_motion_ready) {
            for (unsigned int axis = 0; axis < 3; ++axis) {
                const float delta = position[axis] - th95_player_motion_position[point][axis];
                th95_player_motion_step[point][axis] =
                    delta > -48.0f && delta < 48.0f ? delta : 0.0f;
            }
        } else {
            memset(th95_player_motion_step[point], 0,
                   sizeof(th95_player_motion_step[point]));
        }
        memcpy(th95_player_motion_position[point], position,
               sizeof(th95_player_motion_position[point]));
    }

    th95_player_motion_ready = true;
    for (unsigned int point = 0; point < th95_player_motion_points; ++point) {
        if (th95_player_motion_step[point][0] != 0.0f ||
            th95_player_motion_step[point][1] != 0.0f ||
            th95_player_motion_step[point][2] != 0.0f) {
            th95_player_motion_active = true;
            break;
        }
    }
    th95_player_delta_x = th95_player_motion_step[0][0];
    th95_player_delta_y = th95_player_motion_step[0][1];
}

static unsigned int th95_fresh_input() {
	using Poll = unsigned short(__fastcall*)(int);
	return PlayerInterpolation::PollWithoutState<71 * sizeof(unsigned short)>(
		(Poll)0x00419AE0, 0, (void*)0x004BE218);
}

static bool th95_replay_input(unsigned int* input) {
    if (*CReplayManager::InstancePtr == nullptr ||
        (*CReplayManager::InstancePtr)->mode != 1)
        return false;
    const unsigned char* manager = *(unsigned char* const*)0x004C4E74;
    if (manager != nullptr) {
        const unsigned short* next =
            *(const unsigned short* const*)(manager + 0x10);
        if (next != nullptr) {
            *input = *next;
            return true;
        }
    }
    *input = *(const unsigned short*)0x004BE244;
    return true;
}

static PlayerInterpolation::Step th95_player_predicted_step() {
    PlayerInterpolation::Step step = { 0.0f, 0.0f };
    unsigned char* player = *(unsigned char**)0x004C4E70;
    if (player == nullptr)
        return step;

    unsigned int fresh_input;
    if (*CReplayManager::InstancePtr != nullptr &&
        (*CReplayManager::InstancePtr)->mode == 1) {
        if (!th95_replay_input(&fresh_input))
            return step;
    } else {
        fresh_input = th95_fresh_input();
    }
    const PlayerInterpolation::Controls after =
        PlayerInterpolation::StandardControls(fresh_input, 1);

    const unsigned char* shot_data = *(unsigned char* const*)(player + 1040);
    if (shot_data == nullptr)
        return step;
    step = PlayerInterpolation::FromSpeeds(after.direction, after.focus,
        *(const float*)(shot_data + 0x14), *(const float*)(shot_data + 0x18),
        *(const float*)(shot_data + 0x1C), *(const float*)(shot_data + 0x20));
    if ((fresh_input & 2) != 0) {
        step.x *= 0.22f;
        step.y *= 0.22f;
    }
    const float scale = *(const float*)(player + 10776) * *(const float*)0x004BDED8;
    step.x *= scale;
    step.y *= scale;
    const float* position = (const float*)(player + th95_player_motion_offsets[0]);
    PlayerInterpolation::ClampStep(position[0], position[1], -184.0f, 184.0f, 32.0f, 436.0f,
        &step);
    return step;
}

struct Th95ProjectedPlayerPoint {
    float* position;
    float value[3];
};

static Th95ProjectedPlayerPoint
    th95_projected_player[th95_player_motion_points];
static void th95_player_advance(float t) {
    unsigned char* player = *(unsigned char**)0x004C4E70;
    th95_projected_player_count = 0;
    if (player == nullptr || !th95_player_motion_ready)
        return;
    const PlayerInterpolation::Step predicted = th95_player_predicted_step();
    const float extra_x = predicted.x - th95_player_motion_step[0][0];
    const float extra_y = predicted.y - th95_player_motion_step[0][1];

    for (unsigned int point = 0; point < th95_player_motion_points; ++point) {
        float* position =
            (float*)(player + th95_player_motion_offsets[point]);
        Th95ProjectedPlayerPoint& projected =
            th95_projected_player[th95_projected_player_count++];
        projected.position = position;
        memcpy(projected.value, position, sizeof(projected.value));
        for (unsigned int axis = 0; axis < 3; ++axis) {
            float delta = th95_player_motion_step[point][axis];
            if (axis == 0) {
                if (point == 0)
                    delta = predicted.x;
                else
                    delta += extra_x;
            } else if (axis == 1) {
                if (point == 0)
                    delta = predicted.y;
                else
                    delta += extra_y;
            }
            position[axis] += delta * t;
        }
    }
}

static void th95_player_undo() {
    for (unsigned int i = 0; i < th95_projected_player_count; ++i) {
        const Th95ProjectedPlayerPoint& projected = th95_projected_player[i];
        memcpy(projected.position, projected.value, sizeof(projected.value));
    }
    th95_projected_player_count = 0;
}

bool th95_has_interpolated_objects() {
    if (Config::InterpolatePlayerBody && th95_player_motion_active)
        return true;
    return Config::InterpolateBulletsAndLasers &&
           (th95_bullets_in_play != 0 || th95_lasers_in_play != 0);
}

void th95_diag_dump() {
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

    unsigned int count = th95_diag_count < th95_diag_frames_max
                             ? th95_diag_count
                             : th95_diag_frames_max;
    unsigned int start = th95_diag_count < th95_diag_frames_max
                             ? 0
                             : th95_diag_count % th95_diag_frames_max;

    fprintf(file, "oilp frame interpolation diagnostics\n");
    fprintf(file, "logic frame rate: %.2f, configured presentation rate: %.2f, display refresh: %uHz\n",
            Limiter::game_fps, Limiter::PresentRate(), Limiter::DisplayRefresh());
    fprintf(file, "configured game frame rate: %u, BltPrepareTime %u, sleep %d\n",
            Config::GameFPS, Config::BltPrepareTime, (int)Config::Sleep);
    fprintf(file, "frames recorded: %u\n", count);
    {
        unsigned int gate_calls = 0;
        D3D8Hook::PresentGateStats(&gate_calls);
        fprintf(file, "interpolation gate: %u extra(s) asked, %u dropped; d3d8 presents %u call(s)\n",
                InterpolationDiag::ExtrasAsked(), InterpolationDiag::ExtrasDropped(),
                gate_calls);
    }
    // Whether the rounding was dropped: 90 90 and DD 04 24 mean the draw really runs at the
    // fractional position. 0 means the install never ran, -1 means a site did not match.
    fprintf(file, "pixel snapping: %d of 4 frndint replaced, 0x43ED77 now holds %02X %02X, "
                  "floor at 0x43F576 now holds %02X %02X %02X\n",
            th95_pixel_snapping_patched,
            *(unsigned char*)0x0043ED77, *(unsigned char*)0x0043ED78,
            *(unsigned char*)0x0043F576, *(unsigned char*)0x0043F577, *(unsigned char*)0x0043F578);

    // There is no persistent FPS string in this game: 423790 formats directly into a local text
    // object. Rebuild the same text with the format string at 0x495E24 for comparison.
    {
        char fps_text[32] = {};
        const float fps = *(float*)0x004C4E0C;
        sprintf_s(fps_text, sizeof(fps_text), "%2.1ffps", fps);
        fprintf(file, "game's own frame rate: %.2f, its text (same format): \"%s\", count: %u\n",
                fps, fps_text, *(unsigned int*)0x004C4DF8);
    }

    {
        const double numerator = *(double*)0x004C4DFC;
        const double denominator = *(double*)0x004C4E04;
        const double ratio = denominator != 0.0 ? numerator / denominator : 0.0;
        fprintf(file, "game's own slow-rate ratio: numerator %.4f, denominator %.4f, "
                      "recorded percent %.3f\n",
                numerator, denominator, denominator != 0.0 ? (1.0 - ratio) * 100.0 : 0.0);
    }
    fprintf(file, "frameskip config: %u\n", (unsigned int)*(unsigned char*)0x004C483C);
    {
        const D3D8Hook::PresentInfo present = D3D8Hook::GetPresentInfo();
        fprintf(file,
                "D3D8 present: %ux%u, back buffers %u, swap effect %u, interval 0x%08x, "
                "windowed %d\n",
                present.width, present.height, present.back_buffer_count,
                present.swap_effect, present.presentation_interval, present.windowed ? 1 : 0);
    }

    {
        unsigned char* manager = *(unsigned char**)0x004BDD98;
        if (manager != nullptr) {
            fprintf(file, "bullets: %u on draw chains, %u active slots, manager count %u, "
                          "%u projected forward\n",
                    th95_count_bullet_chain(manager),
                    th95_count_active_bullet_slots(manager),
                    *(unsigned int*)(manager + th95_bullet_count_offset),
                    th95_bullets_projected);
        } else {
            fprintf(file, "bullets: BulletInf is not available\n");
        }
    }
    fprintf(file, "lasers: %u on chain, %u with measured motion, manager count %u\n",
            th95_lasers_in_play, th95_lasers_projected, th95_lasers_managers_say);
    fprintf(file, "player: %u measured points, movement %s, last step %.3f/%.3f px, "
                  "body switch %d, shots switch %d (no player shots in th095)\n",
            th95_player_motion_ready ? th95_player_motion_points : 0,
            th95_player_motion_active ? "active" : "still",
            th95_player_delta_x, th95_player_delta_y,
            Config::InterpolatePlayerBody, Config::InterpolatePlayerShots);

    // Extra draws invoke only RunDrawChain. The screenshot copy is inside the game-present wrapper,
    // and PhotoInf::OnUpdate is a calc-chain callback. Both paths are absent from the extra path.
    // The request ids are checked around every extra to catch accidental photo state changes.
    {
        const Th95PhotoRequestState photo = th95_photo_request_state();
        fprintf(file,
                "photo: %u extra presentations, %u request-state changes, %u game-present calls "
                "from extras, 0 PhotoInf updates in extras, 0 screenshot-copy calls in extras\n",
                th95_extra_presentations, th95_photo_request_changes,
                th95_extra_game_present_calls);
        fprintf(file, "photo request ids: %d/%d, snapshot key: %s (0x%04x)\n",
                photo.first_request, photo.second_request,
                (photo.snapshot_input & 0x800) != 0 ? "down" : "up",
                (unsigned int)photo.snapshot_input);
    }
    fprintf(file,
            "thprac draw-only: %u redraws, %u module misses, %u get-draw signature mismatches, "
            "%u DX8 signature mismatches, %u DX9 signature mismatches, "
            "%u device-null, %u draw-data-null, %u GUI reinitializations, "
            "%u GUI reinitialization signature mismatches, %u D3D8 resets, "
            "last reset caller 0x%08x\n",
            th95_thprac_redraws, th95_thprac_module_misses,
            th95_thprac_get_draw_signature_mismatches,
            th95_thprac_dx8_signature_mismatches,
            th95_thprac_dx9_signature_mismatches,
            th95_thprac_device_null, th95_thprac_draw_data_null,
            th95_thprac_guireinit_count,
            th95_thprac_guireinit_signature_mismatches,
            th95_device_reset_count, (unsigned int)(size_t)th95_last_device_reset_caller);
    {
        const WindowMode::EarlyWindowStats window = WindowMode::GetEarlyWindowStats();
        fprintf(file,
                "window early: %u CreateWindowExA calls, %u main-window calls, "
                "%u applications, last return address 0x%08x\n",
                window.create_calls, window.main_window_calls, window.applications,
                (unsigned int)(size_t)window.last_return_address);
    }
    fprintf(file,
            "startup chain: %u calls, first result %d, last result %d, "
            "flags 0x%08x -> 0x%08x, "
            "reset flag %u -> %u\n",
            th95_startup_chain_calls, th95_startup_chain_first_result,
            th95_startup_chain_result,
            th95_startup_flags_before, th95_startup_flags_after,
            th95_startup_reset_flag_before, th95_startup_reset_flag_after);
    fprintf(file, "window updates: %u calls, %u nonzero, last result %d\n",
            th95_window_update_calls, th95_window_update_nonzero,
            th95_last_window_update_result);
    double presents = 0.0;
    double first = 0.0;
    double last = 0.0;
    for (unsigned int i = 0; i < count; ++i) {
        const Th95DiagFrame& frame =
            th95_diag_frames[(start + i) % th95_diag_frames_max];
        fprintf(file, "frame %4u: %u present(s), backbuffers 0x%08x -> 0x%08x -> 0x%08x",
                i, frame.presents, frame.backbuffer_before, frame.backbuffer_after_game,
                frame.backbuffer_after_extras);
        for (unsigned int p = 0; p < frame.presents && p < th95_diag_presents_max; ++p) {
            fprintf(file, " [%u] %.2fms", p,
                    (double)(frame.present_time[p].QuadPart - frame.base.QuadPart) * 1000.0 /
                        (double)th95_diag_perf_freq.QuadPart);
        }
        fprintf(file, "\n");
        presents += frame.presents;
        if (i == 0)
            first = (double)frame.base.QuadPart;
        last = (double)frame.base.QuadPart;
    }
    if (last > first && count > 0) {
        fprintf(file, "average: %.3f presents per frame, %.1f presentations per second\n",
                presents / (double)count,
                presents * (double)th95_diag_perf_freq.QuadPart / (last - first));
    }

    fclose(file);
    printf("Wrote oilp_diag.txt\n");
}

void th95_project(float t, bool interpolatePlayerBody, bool interpolateBulletsAndLasers) {
    if (interpolatePlayerBody)
        th95_player_advance(t);
    if (interpolateBulletsAndLasers) {
        th95_bullets_advance(t);
        th95_lasers_advance(t);
    }
    InterpolationDiag::Report(
        interpolatePlayerBody && th95_projected_player_count != 0 ? 1u : 0u,
        interpolatePlayerBody && th95_projected_player_count > 1
            ? th95_projected_player_count - 1
            : 0u,
        0u,
        interpolateBulletsAndLasers ? th95_projected_bullet_count : 0u,
        interpolateBulletsAndLasers ? th95_projected_laser_count : 0u);
}

void th95_restore_positions(bool interpolatePlayerBody, bool interpolateBulletsAndLasers) {
    if (interpolatePlayerBody)
        th95_player_undo();
    if (interpolateBulletsAndLasers) {
        th95_bullets_undo();
        th95_lasers_undo();
    }
}

// 4208FF calls the game's complete present wrapper. Running that wrapper first keeps the shutter,
// snapshot file and photo texture copies ahead of every extra pass. All extras then use the D3D8
// bypass present so tools that measure one Present per game frame do not see the interpolated
// presents.
static int th95_present_hook() {
    if (th95_diag_perf_freq.QuadPart == 0)
        QueryPerformanceFrequency(&th95_diag_perf_freq);

    if (th95_in_extra_presentation)
        ++th95_extra_game_present_calls;

    LARGE_INTEGER base;
    QueryPerformanceCounter(&base);
    const unsigned int backbuffer_before = th95_backbuffer_identity();
    th95_drew_frame = true;

    int result = th95_game_present();
    const unsigned int backbuffer_after_game = th95_backbuffer_identity();

    Limiter::MarkFrameWorkEnd();
    ToolState::WatchFrameDrawn();

    LARGE_INTEGER present_time[th95_diag_presents_max] = {};
    unsigned int presents = 1;
    present_time[0] = base;

    using FrameInterpolation::Result;
    FrameInterpolation::Run(th95_drew_frame, base, base.QuadPart - Limiter::FrameStart().QuadPart, [&](float t) {
        FullRedraw::Present8(t);
        return Result::Presented;
    }, presents, present_time);
    th95_extra_presentations += presents - 1;

    const unsigned int backbuffer_after_extras = th95_backbuffer_identity();
    th95_drew_frame = false;

    {
        Th95DiagFrame& frame = th95_diag_frames[th95_diag_count % th95_diag_frames_max];
        frame.base = base;
        frame.presents = presents;
        frame.backbuffer_before = backbuffer_before;
        frame.backbuffer_after_game = backbuffer_after_game;
        frame.backbuffer_after_extras = backbuffer_after_extras;
        for (unsigned int p = 0; p < th95_diag_presents_max; ++p)
            frame.present_time[p] = p < presents ? present_time[p] : present_time[0];
        ++th95_diag_count;
    }

    return result;
}

static void th95_install_interpolation() {
    {
        // 4208AE: call 418DA0, RunDrawChain. Stage 0 keeps this hook installed because th095's
        // startup/render flow depends on the same call shape, but it performs no state capture.
        BYTE* site = (BYTE*)0x004208AE;
        if (site[0] == 0xE8 &&
            *(DWORD*)(site + 1) == 0x00418DA0 - (0x004208AE + 5)) {
            patch_call(0x004208AE, Th95FullRedraw::Render);
        } else {
            printf("th95 draw chain call at 0x4208AE doesn't look like a known one, skipping!\n");
        }
    }
    {
        // 4208FF: call 420920, the game's Present, screenshot and snapshot wrapper.
        BYTE* site = (BYTE*)0x004208FF;
        if (site[0] == 0xE8 &&
            *(DWORD*)(site + 1) == 0x00420920 - (0x004208FF + 5)) {
            patch_call(0x004208FF, th95_present_hook);
        } else {
            printf("th95 present call at 0x4208FF doesn't look like a known one, skipping!\n");
        }
    }
    {
        BYTE* site = (BYTE*)0x0042379E;
        if (site[0] == 0xE8 &&
            *(DWORD*)(site + 1) == 0x00424720 - (0x0042379E + 5)) {
            patch_call(0x0042379E, th95_fps_update_gate);
        } else {
            printf("th95 FPS update call at 0x42379E doesn't look like a known one, skipping!\n");
        }
    }

    // The actual presentation rate is counted by the D3D8 Present path. ShowOverlay still decides
    // which readouts are shown (see overlay.h).
    printf("Frame interpolation: th95 enemy bullets and lasers installed (setting %d)\n",
           Config::Interpolation);
}

static void th95_install_fps_measurement() {
    BYTE* site = (BYTE*)0x004247A0;
    if (site[0] == 0xD9 && site[1] == 0x9A &&
        site[2] == 0x9C && site[3] == 0x07) {
        patch_jmp(0x004247A0, th95_fps_rate_hook);
        BYTE nop = 0x90;
        patch_bytes(0x004247A5, &nop, sizeof(nop));
    } else {
        printf("th095 fps rate store at 0x4247A0 doesn't look like a known one, skipping!\n");
    }
}

int __fastcall th95_window_update_hook(void* self) {
    IDirect3DDevice8* device = th95_device();
    if (device != nullptr) {
        D3D8Hook::Install(device);
        if (th95_thprac_guireinit_pending)
            th95_reinitialize_thprac_after_device_reset();
    }

    // thprac and dinput8 proxies inject this DLL during process initialization, while the
    // standalone oilp loader injects it immediately before the entrypoint. Installing the new
    // Render hooks during process initialization leaves th095 stuck before its main loop. Defer
    // them until the first window update, after the game's globals and D3D device exist.
    if (!th95_interpolation_install_attempted) {
        th95_interpolation_install_attempted = true;
        // Always install here; the present hook adds extra presentations only while the in-game
        // settings ask for them, so the switch works without restarting.
        th95_install_interpolation();
    }

    Limiter::Tick();
    th95_last_window_update_result = CWindowManager__Update(self);
    ++th95_window_update_calls;
    if (th95_last_window_update_result != 0)
        ++th95_window_update_nonzero;
    return th95_last_window_update_result;
}

// ---------------------------------------------------------------------------
// Bullet pixel snapping
// ---------------------------------------------------------------------------
//
// Two layers, the shape th11, th12, th125 and th128 have. sub_43F4A0 builds the four vertices and
// calls the CRT's floor (0x4865C0) twice - 0x43F576 for the left edge and 0x43F68C for the top,
// both preceded by fstp qword [esp] (DD 1C 24) - then reaches sub_43ECD0, which rounds what came out
// with the four frndint at 0x43ED77, 0x43ED85, 0x43ED93 and 0x43EDA1.
//
// Both layers go. Dropping only the frndint leaves the vertices whole, and dropping only the floor
// would leave the frndint putting the rounding back. The two calls become fld qword ptr [esp] plus
// two NOPs, and the four frndint become NOPs.
//
// No copy of the sprite. Most of the bullet atlas is already 32-bit - etama.png (229 sprites) and
// etama6.png (52) are A8R8G8B8, and their 8-bit antialiased edge absorbs a sample that crosses the
// sprite rectangle. The two 16-bit sheets, etama2.png (30 sprites) and etama3.png (7), keep the
// hard edge this game was drawn with; they are a small enough part of the drawing that the copy
// was left out, the same call th10 through th128 make.
static void th95_install_bullet_pixel_snapping() {
    static const unsigned int floor_sites[] = { 0x0043F576, 0x0043F68C };
    static BYTE drop_floor[] = { 0xDD, 0x04, 0x24, 0x90, 0x90 };
    static const unsigned int rounding[] = { 0x0043ED77, 0x0043ED85, 0x0043ED93, 0x0043EDA1 };
    th95_pixel_snapping_patched = -1;
    for (unsigned int i = 0; i < 2; i++) {
        const BYTE* site = (const BYTE*)floor_sites[i];
        if (site[0] != 0xE8 || *(const DWORD*)(site + 1) != 0x004865C0 - (DWORD)floor_sites[i] - 5) {
            printf("th095 floor call at 0x%08X doesn't look like a known one, skipping!\n", floor_sites[i]);
            return;
        }
    }
    for (unsigned int i = 0; i < 4; i++) {
        if (*(BYTE*)rounding[i] != 0xD9 || *(BYTE*)(rounding[i] + 1) != 0xFC) {
            printf("th095 sprite rounding at 0x%08X doesn't look like a known one, skipping!\n", rounding[i]);
            return;
        }
    }
    for (unsigned int i = 0; i < 2; i++)
        patch_bytes(floor_sites[i], drop_floor, sizeof(drop_floor));
    for (unsigned int i = 0; i < 4; i++) {
        BYTE nop[2] = { 0x90, 0x90 };
        patch_bytes(rounding[i], nop, sizeof(nop));
    }
    th95_pixel_snapping_patched = 4;
    printf("th095 sprites drawn at their fractional position (two floor calls and four frndint dropped)\n");
}

void th95_install_patches() {
    D3D8Hook::SetDeviceResetCallback(th95_on_device_reset);
    D3D8Hook::SetDirect3DCreateCallback(th95_before_direct3d_create);

    {
        // 4203E0: call 423D60, the first calculation-chain step of WinMain.
        BYTE* site = (BYTE*)0x004203E0;
        if (site[0] == 0xE8 &&
            *(DWORD*)(site + 1) == 0x00423D60 - (0x004203E0 + 5)) {
            patch_call(0x004203E0, th95_startup_chain_hook);
        } else {
            printf("th95 startup chain call at 0x4203E0 doesn't look like a known one, "
                   "skipping diagnostics!\n");
        }
    }

    {
        // Skip the original frame limiter
        BYTE patch[] = { 0xEB };
        patch_bytes(0x004207DA, patch, sizeof(patch));
    }
    {
        // Don't sleep in the main loop
        BYTE patch[] = { 0x90, 0x90, 0x90, 0x90, 0x90, 0x90 };
        patch_bytes(0x004207C3, patch, sizeof(patch));
    }
    {
        // Hook window update
        patch_call(0x0042046F, th95_window_update_hook);
    }
    if (Config::FixBulletPixelSnapping)
        th95_install_bullet_pixel_snapping();
    if (Config::CalcFPS)
        th95_install_fps_measurement();
}

// PauseInf lives for the game's lifetime; +4 is zero while the pause screen is closed.
static bool th95_paused() {
    unsigned char* pause = *(unsigned char**)0x004C4E38;
    return pause != nullptr && *(int*)(pause + 4) != 0;
}

FPSTarget th95_replay_callback() {
    if (*CReplayManager::InstancePtr && (*CReplayManager::InstancePtr)->mode == 1) {
        if (th95_paused())
            return FPSTarget::Game;
        // TODO: Reverse engineer this struct instead of being lazy
        auto input = *(DWORD*)0x004BE218;
        if (input & InputState::Focus)
            return FPSTarget::ReplaySlow;
        else if (input & (InputState::Skip | InputState::Shoot))
            return FPSTarget::ReplaySkip;
    }
    return FPSTarget::Game;
}
