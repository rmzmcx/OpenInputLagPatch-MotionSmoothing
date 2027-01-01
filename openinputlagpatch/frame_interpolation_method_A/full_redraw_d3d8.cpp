#include <stdio.h>
#include <string.h>
#include <Windows.h>
#include "d3d8/d3d8.h"
#include "d3d8_hook.h"
#include "tool_state.h"
#include "config.h"
#include "games/touhou9_render.h"
#include <TlHelp32.h>
#include "games/touhou95_render.h"
#include <math.h>
#include "games/touhou6_render.h"
#include "games/touhou7_render.h"
#include "games/touhou8_render.h"
#include "games.h"
#include "game_specific.h"

// th06
// The device the frame is drawn with and presented through. The game reads it from here itself
// (0x420774, 0x420B5C): g_Supervisor.d3dDevice, i.e. CEngine::Instance + 8
static IDirect3DDevice8* th6_device() {
    return *(IDirect3DDevice8**)0x006C6D20;
}

// g_Supervisor.viewport. The play field is drawn inside a viewport of its own, and it is written from
// both sides of a frame:
//
//   - GameManager_OnUpdate (calc chain priority 4) sets it to the play field out of
//     g_GameManager.gameRegionScreenPos / gameRegionSize (GameManager.cpp:116), builds the stage's
//     camera out of its size (GameManager::SetupCamera, GameManager.cpp:511: centre = size/2, aspect
//     = width/height, distance = halfHeight / tan(fov/2); it sets D3DTS_VIEW and D3DTS_PROJECTION with
//     it) and sets the device's viewport to it.
//   - The HUD, the full screen effects, the menus and the results screen set it back to the whole
//     640x480 screen while they draw (Gui.cpp:1115, ScreenEffect.cpp:31 and :133, AsciiManager.cpp:217,
//     ResultScreen.cpp:1744), and Stage_OnDrawLowPrio sets its depth range for the stage background
//     (Stage.cpp:263).
//
// So the value an extra pass finds there is the one the frame's own pass *ended* with, and the extras
// have to start from the one that pass started with, the same way th07 does. The device's own viewport
// and the view / projection matrices are put back with it (the draw callbacks write those as well:
// Stage_OnDrawLowPrio rebuilds the stage background's camera from the viewport at Stage.cpp:265, and
// the menus set their own transforms before drawing).
//
// The view and projection matrices exist twice, and both have to be put back: g_Supervisor.viewMatrix
// (0x6C6D60) and g_Supervisor.projectionMatrix (0x6C6DA0) are what the stage is *projected* with -
// Stage::RenderObjects culls every object by projecting it through them (Stage.cpp:512-546) and places
// the billboard quads (autoRotate == 2) by projecting their corners with them and drawing the result
// (Stage.cpp:625-640) - while the device holds its own copy of the two. Both are set together by
// GameManager::SetupCamera (GameManager.cpp:507) in the calculation chain, and then *changed* during
// the pass by the stage background's own camera (GameManager::SetupCameraStageBackground, called from
// Stage_OnDrawLowPrio at Stage.cpp:265, GameManager.cpp:534). So at the end of a pass they hold the
// background's camera, at the start of the next one the calculation chain has put the play field's
// back - and an extra pass that only restored the device's would cull and place the stage with a
// camera the frame's own pass never used.
// The supervisor and the device keep separate copies. Reading the HUD's
// final viewport here would shift and unclip the entire play field.
struct CameraAddresses {
    D3DVIEWPORT8* viewport;
    D3DMATRIX* view;
    D3DMATRIX* projection;
};

static const CameraAddresses th6_camera = {
    (D3DVIEWPORT8*)0x006C6DE0, (D3DMATRIX*)0x006C6D60, (D3DMATRIX*)0x006C6DA0
};
static const CameraAddresses th7_camera = {
    (D3DVIEWPORT8*)0x00575A18, (D3DMATRIX*)0x00575998, (D3DMATRIX*)0x005759D8
};

struct Scene8 {
    D3DVIEWPORT8 game_viewport, device_viewport;
    D3DMATRIX view, projection, device_view, device_projection;
    bool captured, has_transforms;

    void Save(IDirect3DDevice8* device, const CameraAddresses& camera) {
        captured = device != nullptr;
        if (captured) {
            device->GetViewport(&device_viewport);
            has_transforms = SUCCEEDED(device->GetTransform(D3DTS_VIEW, &device_view)) &&
                SUCCEEDED(device->GetTransform(D3DTS_PROJECTION, &device_projection));
        }
        game_viewport = *camera.viewport;
        view = *camera.view;
        projection = *camera.projection;
    }

    void Restore(IDirect3DDevice8* device, const CameraAddresses& camera) const {
        if (!captured)
            return;
        *camera.viewport = game_viewport;
        *camera.view = view;
        *camera.projection = projection;
        device->SetViewport(&device_viewport);
        if (has_transforms) {
            device->SetTransform(D3DTS_VIEW, &device_view);
            device->SetTransform(D3DTS_PROJECTION, &device_projection);
        }
    }
};

static Scene8 scene8;

// The depth buffer. The calculation chain clears it once a frame - GameManager_OnUpdate sets the play
// field viewport, builds the camera, sets the device's viewport and then clears the depth buffer out
// of it (GameManager.cpp:125-126, Clear(0, NULL, D3DCLEAR_ZBUFFER, g_Stage.skyFog.color, 1.0f, 0)) -
// so the frame's own draw starts with an empty one. A pass that runs after the frame's own pass does
// not: it is depth tested against the values that pass left behind, which are the depths of
// everything it drew, including what it drew last. The HUD is drawn last and its quads sit in front
// of the stage background and of circles drawn behind an enemy's sprite - so those, which the frame's
// own pass draws first and without anything in front of them, would fail the depth test in the extras
// and simply not be drawn there. That is a picture that changes between the presentations of one
// frame (the frame rate the extras present at), which shows as flashing. Clearing the depth buffer
// with the viewport the game clears it with puts the extra pass back in the depth state the frame's
// own pass started from; it is done outside BeginScene, the same way the game does it.
static void th6_clear_depth_buffer(IDirect3DDevice8* device) {
    device->Clear(0, nullptr, D3DCLEAR_ZBUFFER, *(D3DCOLOR*)0x00487B60, 1.0f, 0);
}

// The AnmManager's caches of what it has already told the device to do (AnmManager::current*). An
// extra presentation draws through the same manager, and a cache that still says "this is already
// set" makes the pass skip the corresponding device call - but the pass it repeats ended by setting
// the device's texture to NULL (the block's last step) and, with ShowOverlay on, by the patch's
// overlay binding its own font texture and states, which a D3D8 state block does not put back. So the
// caches do not describe the device any more, and they are all forgotten here so that the pass sets
// what it draws with, the way the game's own pass does when it starts a frame.
//
// The one that matters most in this game is the sprite cache. The texture bind sits *inside* the
// "the sprite changed" branch here (AnmManager::DrawSprite, AnmManager.cpp:538-554 = 0x43288E..0x4328E8:
// `cmp currentSprite, vm->sprite` and only then `cmp currentTexture, textures[sourceFileIndex]`), so a
// sprite whose pointer is the same as the one that was drawn last skips the bind as well - and since
// the game's own pass ends with SetTexture(0, NULL), that leaves those sprites drawn with no texture
// at all (a white quad, the vertex colour) until some draw uses a different sprite. That is what the
// first test showed as bullets and lasers coming out washed out/overexposed in places, and it made the
// extra presentations differ from the frame's own one. th07 and th08 only forget the texture because
// their texture check is not nested inside the sprite one; here both have to go.
//
// The values the caches are set to are the ones Supervisor_OnDraw itself resets them to at the start
// of every draw pass (0x4237A8 sprite = NULL, 0x4237BA texture = NULL, 0x4237CC vertex shader = 0xFF,
// 0x4237DE blend mode = 0xFF, and the colour op / z write disable the same way), i.e. the game's own
// "nothing is set yet" values. currentTextureFactor is deliberately left alone: this pass does not
// keep a record of what the game sets it to either.
static const unsigned int th6_anm_texture_offset = 0x210B8;

static const unsigned int th6_anm_blend_mode_offset = 0x210BC;

static const unsigned int th6_anm_color_op_offset = 0x210BD;

static const unsigned int th6_anm_vertex_shader_offset = 0x210BE;

static const unsigned int th6_anm_z_write_offset = 0x210BF;

static const unsigned int th6_anm_sprite_offset = 0x210C0;

static void th6_forget_anm_cache() {
    unsigned char* manager = *(unsigned char**)0x006D4588;
    if (manager == nullptr)
        return;

    *(void**)(manager + th6_anm_sprite_offset) = nullptr;
    *(void**)(manager + th6_anm_texture_offset) = nullptr;
    manager[th6_anm_blend_mode_offset] = 0xFF;
    manager[th6_anm_color_op_offset] = 0xFF;
    manager[th6_anm_vertex_shader_offset] = 0xFF;
    manager[th6_anm_z_write_offset] = 0xFF;
}

// The state DrawFpsCounter (0x423F3F) works in. It is called from the draw chain, so every extra
// presentation runs it once more, and this is what puts the game's accounting back the way its own
// pass left it:
//
//     0x6C6D08  g_NumFramesSinceLastTime, the count of passes in the current half second
//               (0x423F71, 0x423F78 and 0x423F82 add to it, 0x423FE0 clears it)
//     0x6C6D0C  g_LastTime, where that half second started (0x423F63 at startup, 0x423FDB when a
//               window closes)
//     0x6C6C08  g_FpsCounterBuffer, the "%.02ffps" text the count is drawn as (sprintf at 0x423FF9,
//               handed to g_AsciiManager.AddString at 0x4240E9 unless the game is in an ending)
//     0x6C6ECC  Supervisor::unk1b4, and 0x6C6ED0 unk1b8, how much frame rate the run lost; the two of
//               them are accumulated while the game is in a menu (0x424001..0x4240B5) and their ratio
//               is what the results screen shows (ResultScreen.cpp:1670) and a replay records
//               (ReplayManager.cpp:400)
//     0x6C6D10  the "the static local above has been initialised" flag, which 0x423F58 writes once on
//               the game's first call
//
// That list is every absolute address the function writes (0x423F3F to 0x4240F0), plus the text buffer
// its sprintf writes into. They are saved and put back as one block, which is what keeps the game's
// own reading of its frame rate at 60 and its lost frame rate at zero no matter how many times a frame
// is presented.
struct Th6FpsState {
    unsigned int frames_since_last_time; // 0x6C6D08
    unsigned int last_time;              // 0x6C6D0C
    unsigned int last_time_guard;        // 0x6C6D10
    char fps_text[256];                  // 0x6C6C08
    float rate_accumulator;              // g_Supervisor.unk1b4, 0x6C6ECC
    float rate_denominator;              // g_Supervisor.unk1b8, 0x6C6ED0
};

static void th6_fps_state_save(Th6FpsState* state) {
    state->frames_since_last_time = *(unsigned int*)0x006C6D08;
    state->last_time = *(unsigned int*)0x006C6D0C;
    state->last_time_guard = *(unsigned int*)0x006C6D10;
    memcpy(state->fps_text, (void*)0x006C6C08, sizeof(state->fps_text));
    state->rate_accumulator = *(float*)0x006C6ECC;
    state->rate_denominator = *(float*)0x006C6ED0;
}

static void th6_fps_state_restore(const Th6FpsState* state) {
    *(unsigned int*)0x006C6D08 = state->frames_since_last_time;
    *(unsigned int*)0x006C6D0C = state->last_time;
    *(unsigned int*)0x006C6D10 = state->last_time_guard;
    memcpy((void*)0x006C6C08, state->fps_text, sizeof(state->fps_text));
    *(float*)0x006C6ECC = state->rate_accumulator;
    *(float*)0x006C6ED0 = state->rate_denominator;
}

// Where the user's tool builds its frame and where it draws it (see tool_state.h). thprac's th06
// module hooks the return of Chain::RunCalcChain (0x41CAAC) with its "th06_update" hook to build its
// overlay frame and the return of Chain::RunDrawChain (0x41CB6D) with its "th06_render" hook to draw
// it (thprac_th06.cpp, EHOOK_DY(th06_update, 0x41caac) and EHOOK_DY(th06_render, 0x41cb6d)); both are
// plain `ret`s, so the defaults are right for them.
static unsigned char* th6_tool_frame_address = (unsigned char*)0x0041CAAC;

static unsigned char* th6_tool_draw_address = (unsigned char*)0x0041CB6D;

// Runs where the game's own draw starts: remembers what the frame is drawn with, and watches for the
// tool's frame (its overlay is built by now, from the calculation chain's return, and drawn on the
// return of the draw chain inside the block below).
void th6_begin_game_draw() {
    scene8.Save(th6_device(), th6_camera);

    // The frame's own movement of the player, its two orbs and its own shots (see the stage 1
    // comment above): sampled once a frame, where the calculation chain has already run. (With the
    // game's own frame skip turned on a frame can run the calculation chain and the draw more than
    // once; the sample is taken at the first of those, the same way th07 and th08 take it, which
    // leaves the extras projecting a frame's worth of movement the frame before the last one in that
    // case.)
    if (!th6_drew_frame) {
        th6_player_measure();
        th6_shots_measure();
        th6_lasers_measure();
    }

    ToolState::WatchFrameReady(th6_tool_frame_address, th6_tool_draw_address);
}

// One extra presentation of the frame: the block the game draws a frame with, once more, so the state
// the game is in is drawn and presented again.
//
// t is where this presentation sits between the game's own one and the next one, i.e. how far the
// objects it draws are moved forward; t = 0 is the state the game's own presentation showed. The
// stage 1 code below projects the objects forward by it.
static void prepare6(IDirect3DDevice8* device) {
    scene8.Restore(device, th6_camera);

    // The manager's caches do not describe the device any more (see th6_forget_anm_cache)
    th6_forget_anm_cache();

    // The frame's own pass drew against an empty depth buffer; this pass has to as well (the viewport
    // above is the one the game clears it with)
    th6_clear_depth_buffer(device);
}

// th07
// The device the frame is drawn with and presented through. The game reads it from here itself
// (0x43471A, 0x4345D1): g_Supervisor.d3dDevice
static IDirect3DDevice8* th7_device() {
    return *(IDirect3DDevice8**)0x00575958;
}

// What the frame's own draw was started with - an extra presentation has to start from the same
// state, and in this game that state is not all on the device.
//
// The important one is g_Supervisor.viewport (0x575A18). The play field is drawn inside a viewport
// of its own: GameManager::OnUpdate sets it to the arcade region, (32, 16, 384, 448)
// (GameManager.cpp:143, at calc chain priority 2, so it is set before every draw), the HUD and the
// full screen effects set it back to (0, 0, 640, 480) (Gui.cpp:1451, ScreenEffect.cpp:167), and the
// menus set it to the arcade region again (AsciiManager.cpp:800). Two things read it:
//
//   - AnmManager::SyncRenderState calls SetViewport with it every time a sprite's camera mode
//     changes (0x44EE18..0x44EE6C, the mode at AnmManager+0x2E4D4). That is what puts the play
//     field's draws into the play field's viewport at all.
//   - Stage::SetupCameraStageBackground builds the stage's camera out of its size
//     (Stage.cpp:1126: centerX = Width/2, centerY = Height/2, aspectRatio = Width/Height,
//     eyeZ = centerY / tan(fov/2)).
//
// So a pass that starts with the full screen viewport in there draws the whole 3D scene - the stage
// background, the art around the play field, the bullets - through a camera built for 640x480 and
// into a 640x480 viewport instead of the play field's. The background jumps, what belongs inside the
// play field is no longer clipped to it, and the art at its sides is drawn over. That is what the
// extras did: the value they found there was the one the frame's own pass had *ended* with, which is
// the full screen one the HUD leaves behind - not the one that pass started with.
//
// Two more pieces of the same state: AnmManager's draw offset (AnmManager+0x18, a Float2 that
// AnmManager.cpp:821 adds to every 2D quad and ScreenEffect.cpp:274 sets for the screen shake) and
// its cached camera mode (AnmManager+0x2E4D4), which says where the viewport and the camera are set
// up again - putting it back makes the extra pass run those setups in the same places the frame's
// own pass ran them.
//
// The view and projection matrices are put back as well, off the device like the viewport (the
// device's own viewport is the full screen one the game sets at 0x434799..0x4347D4 before the
// calculation chain)).
//
// The matrices exist twice, and both have to be put back. g_Supervisor.viewMatrix /
// projectionMatrix (0x575998 / 0x5759D8) are what the *drawing* projects with:
// AnmManager::CalcProjectedTransform (0x4501A0) hands them to D3DXVec3Project for every
// DrawProjected quad (AnmManager.cpp:1349..1366) - which is how the picture that shrinks into the
// corner at the end of a stage is drawn - and Stage::RenderObjects culls and places the stage with
// them (0x407CDE..0x407DA4 push all three globals). They are rewritten during a pass: by
// GameManager::SetupCamera from the calculation chain, and by
// GameManager::SetupCameraStageBackground from Stage_OnDrawLowPrio. A pass that only restores the
// device's copies therefore project with the camera the last pass *ended* with, which is not the one
// the pass it repeats started with whenever the calculation chain changes the camera between frames
// (a stage transition does). Restoring both copies is the same rule the viewport and the offset
// follow: an extra presentation starts from the state the game's own pass started from. (th06 needs
// the same and has it; th08 sets both globals once in main.cpp:729 and never again, so it does not.)

static float th7_scene_offset[2] = {};

static unsigned char th7_scene_camera_mode = 0;

// g_Supervisor.viewport, and the AnmManager fields above

static const unsigned int th7_anm_offset = 0x18;

static const unsigned int th7_anm_camera_mode = 0x2E4D4;

// Where the user's tool builds its frame and where it draws it (see tool_state.h). thprac's th07
// module hooks the return of Chain::RunCalcChain (0x42FDF8) with its "th07_update" hook to build
// its overlay frame and the return of Chain::RunDrawChain (0x42FEB9) with its "th07_render" hook to
// draw it; both are plain `ret`s, so the defaults are right for them.
static unsigned char* th7_tool_frame_address = (unsigned char*)0x0042FDF8;

static unsigned char* th7_tool_draw_address = (unsigned char*)0x0042FEB9;

// Runs where the game's own draw starts: remembers what the frame is drawn with, and watches for
// the tool's frame (its overlay is built by now, from the calculation chain's return, and drawn on
// the return of the draw chain inside the block below).
void th7_begin_game_draw() {
    scene8.Save(th7_device(), th7_camera);

    void* manager = th7_texture_manager();
    if (manager != nullptr) {
        th7_scene_offset[0] = *(float*)((char*)manager + th7_anm_offset);
        th7_scene_offset[1] = *(float*)((char*)manager + th7_anm_offset + 4);
        th7_scene_camera_mode = *(unsigned char*)((char*)manager + th7_anm_camera_mode);
    }

    // The frame's own movement of the player, its options and its own shots (see the stage 1
    // comment below): sampled once a frame, where the calculation chain has already run. (With the
    // game's own frame skip turned on a frame can run the calculation chain and the draw more than
    // once; the sample is taken at the first of those, the same way th08 takes it, which leaves the
    // extras projecting a frame's worth of movement the frame before the last one in that case.)
    if (!th7_drew_frame) {
        th7_player_measure();
        th7_shots_measure();
        th7_lasers_measure();
    }

    ToolState::WatchFrameReady(th7_tool_frame_address, th7_tool_draw_address);
}

// The AnmManager's cached copy of the texture it last bound (AnmManager+0x2E4CC, compared against
// the sprite's texture at 0x44F3D0 in AnmManager::DrawInner and only re-bound when they differ).
//
// An extra presentation draws through the same manager, and the pass it repeats ended by setting
// the device's texture to NULL (the block's last step) - and, with ShowOverlay on, by the patch's
// overlay binding its own font texture, which a D3D8 state block does not put back. Either way the
// device no longer holds what that cache says it holds, and since the manager only calls SetTexture
// when the cache says it has to, the first sprites an extra draws would come out with whatever was
// left bound. Forgetting the cache makes the pass bind what it draws, exactly the way the game's
// own pass does when it starts a frame.
//
// (0x4B9E44 holds the manager the game itself draws through - see CTextureManager::InstancePtr.)
static void th7_forget_anm_texture() {
    void* manager = th7_texture_manager();
    if (manager != nullptr)
        *(void**)((char*)manager + 0x2E4CC) = nullptr;
}

// The state Supervisor::DrawFpsCounter (0x4390A5) works in. It is called from the draw chain (see
// the comment above), so every extra presentation runs it once more, and this is what puts the
// game's accounting back the way its own pass left it:
//
//     0x135E1F0  the count of passes since the last window started (0x4390C4..0x4390CE)
//     0x135E2A0  when the window started, and 0x135E2A4 whether it has one
//                (the two only exist for the timeGetTime path, 0x4390E0..0x439157; the half
//                second timing the game uses here goes through the performance counter at
//                0x135E298 - 0x4392AF..0x439321 - off g_Supervisor.perfFrequency at 0x575BBC)
//     0x135DFEC  how many 500ms windows have been counted (0x439326..0x43934B)
//     0x135E0F0  the "%.02ffps" text the count is drawn as (sprintf at 0x43918D)
//     0x135DFF0  the replay speed text ("%2d", sprintf at 0x43928E)
//     0x575AD0 / 0x575AD4  Supervisor::framerateMultiplier and fpsAccumulator, the frame rate
//                correction the count drives (0x4391BB..0x439251); their ratio is the frame rate a
//                replay is recorded with (ReplayManager.cpp:626, ResultScreen.cpp:1176)
//     0x575AD8  Supervisor::curFps, the rounded frame rate (0x439274)
//
// They are saved and put back as one block, which is what keeps the game's own reading of its frame
// rate at 60 no matter how many times a frame is presented.
struct Th7FpsState {
    unsigned int frames_since_last_time; // 0x135E1F0
    unsigned int last_time;              // 0x135E2A0
    unsigned int last_time_valid;        // 0x135E2A4
    LARGE_INTEGER perf_counter;          // 0x135E298
    unsigned int update_counter;         // 0x135DFEC
    char fps_text[256];                  // 0x135E0F0
    char replay_text[256];               // 0x135DFF0
    float framerate_multiplier;          // 0x575AD0
    float fps_accumulator;               // 0x575AD4
    short cur_fps;                       // 0x575AD8
};

static void th7_fps_state_save(Th7FpsState* state) {
    state->frames_since_last_time = *(unsigned int*)0x0135E1F0;
    state->last_time = *(unsigned int*)0x0135E2A0;
    state->last_time_valid = *(unsigned int*)0x0135E2A4;
    state->perf_counter = *(LARGE_INTEGER*)0x0135E298;
    state->update_counter = *(unsigned int*)0x0135DFEC;
    memcpy(state->fps_text, (void*)0x0135E0F0, sizeof(state->fps_text));
    memcpy(state->replay_text, (void*)0x0135DFF0, sizeof(state->replay_text));
    state->framerate_multiplier = *(float*)0x00575AD0;
    state->fps_accumulator = *(float*)0x00575AD4;
    state->cur_fps = *(short*)0x00575AD8;
}

static void th7_fps_state_restore(const Th7FpsState* state) {
    *(unsigned int*)0x0135E1F0 = state->frames_since_last_time;
    *(unsigned int*)0x0135E2A0 = state->last_time;
    *(unsigned int*)0x0135E2A4 = state->last_time_valid;
    *(LARGE_INTEGER*)0x0135E298 = state->perf_counter;
    *(unsigned int*)0x0135DFEC = state->update_counter;
    memcpy((void*)0x0135E0F0, state->fps_text, sizeof(state->fps_text));
    memcpy((void*)0x0135DFF0, state->replay_text, sizeof(state->replay_text));
    *(float*)0x00575AD0 = state->framerate_multiplier;
    *(float*)0x00575AD4 = state->fps_accumulator;
    *(short*)0x00575AD8 = state->cur_fps;
}

// One extra presentation of the frame: the block the game draws a frame with, once more, so the
// state the game is in is drawn and presented again.
//
// t is where this presentation sits between the game's own one and the next one, i.e. how far the
// objects it draws are moved forward; t = 0 is the state the game's own presentation showed. The
// stage 1 code below projects the objects forward by it.
static void prepare7(IDirect3DDevice8* device) {
    scene8.Restore(device, th7_camera);
    if (scene8.captured) {
        void* manager = th7_texture_manager();
        if (manager != nullptr) {
            *(float*)((char*)manager + th7_anm_offset) = th7_scene_offset[0];
            *(float*)((char*)manager + th7_anm_offset + 4) = th7_scene_offset[1];
            *(unsigned char*)((char*)manager + th7_anm_camera_mode) = th7_scene_camera_mode;
        }
    }

    // Whatever was left bound is not what the manager thinks it is (see th7_forget_anm_texture)
    th7_forget_anm_texture();
}

// th08
// The game's own calls the extra presentations make, at the addresses the game calls them from (see
// the frame above). The draw chain takes the supervisor's critical section itself, so it can be run
// from inside the frame the same way the game runs it.
static void** th8_anm_manager = (void**)0x018BDC90; // g_AnmManager

static void* th8_supervisor = (void*)0x017CE758;    // g_Supervisor

static void* th8_chain = (void*)0x0164F548;         // g_Chain

static DWORD* th8_fog_state = (DWORD*)0x017CEAA8;   // g_Supervisor.fogState

static auto th8_clear_vertex_buffer = (void(__fastcall*)(void*))0x00462E00; // 0x441FC8

static auto th8_flush_vertex_buffer = (void(__fastcall*)(void*))0x00462E40; // 0x441FF7

static auto th8_disable_fog = (int(__fastcall*)(void*))0x00448229;          // 0x441FDD

static auto th8_run_draw_chain = (int(__fastcall*)(void*))0x0043CB60;       // 0x441FEC

// What the scene is drawn with, taken off the device where the game's own draw pass starts (the
// viewport is set to the play field while the stage is drawn and put back by the HUD, and the menus
// change it too, so an extra presentation has to put back whatever the frame it repeats used)
static D3DVIEWPORT8 th8_scene_viewport = {};

static D3DMATRIX th8_scene_view = {};

static D3DMATRIX th8_scene_projection = {};

static bool th8_scene_transforms = false;

// The screen shake, AnmManager::screenShakeOffset (a Float2 at AnmManager+0x1C, written by
// ScreenEffect::CalcShake 0x45BDC0 and read by every 2D draw, AnmManager.cpp:995..1002), taken the
// same way and for the same reason.
//
// It is set in the calculation chain and cleared *inside* the draw pass: the HUD's ascii pass zeroes
// it once the game has drawn everything it is meant to shake (AsciiManager.cpp:1773). So by the time
// the game's own pass ends the value is gone, and an extra pass that does not put it back draws the
// play field, the bullets, the enemies and the player without any shake at all. With three
// presentations per frame that is one shaken picture and two still ones, which reads as the shake
// having a third of its amplitude - exactly how the th08 screen shake was reported as weakened.
//
// th06 needs nothing like this: its ScreenEffect_ShakeScreen moves the play field's own rectangle
// (GameManager::gameRegionScreenPos), which the draw pass never clears. th07 has the same pattern as
// this game and already puts its AnmManager offset back (th7_scene_offset).
static float th8_scene_shake[2] = {};

// The AnmManager's cached copy of the texture it last bound (AnmManager+0x24BC, compared against
// the sprite's texture at 0x464CCB in AnmManager::DrawInner and only re-bound when they differ).
//
// An extra presentation draws through the same manager, and the pass it repeats ended by setting
// the device's texture to NULL (0x44200E, the game's own last step) - and, with ShowOverlay on, by
// the overlay binding its own font texture. Either way the device no longer holds what that cache
// says it holds, and since the manager only calls SetTexture when the cache says it has to, the
// first sprites the extra draws would come out with whatever was left bound: the frame rate text
// and the loading screen's text end up as plain white quads with the overlay off, and as pieces of
// the overlay's font atlas (text that looks smeared) with it on. Forgetting the cache makes the
// pass bind what it draws, exactly the way the game's own pass does when it starts a frame.
//
// (0x18BDC90 holds the manager the game itself draws through - see th8_anm_manager.)
static void th8_forget_anm_texture() {
    if (*th8_anm_manager != nullptr)
        *(void**)((char*)*th8_anm_manager + 0x24BC) = nullptr;
}

// The state Supervisor::CalculateFps (0x446F53) works in. It is called from the draw chain (see the
// comment above), so every extra presentation runs it once more, and this is what puts the game's
// accounting back the way its own pass left it:
//
//     0x17CF4C0  the count of draw passes in the current window (0x446F72, 0x446F7C, 0x446FCE)
//     0x17CF4B8  when that window started and 0x17CF4BC whether it has one (0x446F8E..0x447008)
//     0x17CF3B8  the "%.02ffps" text that count is drawn as (sprintf at 0x44703B)
//     0x17CF2B8  the replay speed text ("%2d", sprintf at 0x447137)
//     0x17CF2A8..0x17CF2B4  the state that the replay path of the counter keeps
//     (0x447149..0x4471DF; the branch it is on is dead in this build - 0x17CEA58 is only ever read)
//     0x17CE8E8  Supervisor::lagNumerator, the lag the game compensates its frame rate for
//     0x17CE8EC  Supervisor::lagDenominator, the other half of that measurement: the two are the
//     game's own "how much of the frame rate was lost" ratio (every consumer divides the first by
//     this one - SaveReplay 0x453676, ResultScreen::DrawFinalStats 0x458183, the replay list
//     0x4563E5 - and its score/rank and the replay's recorded slowdown rate come out of it). The
//     function adds 60.0 to it per draw pass (0x447069..0x447072) and 30.0 to 60.0 to the numerator,
//     so a pass the extras run without putting this back skews the ratio: that is what "the
//     processing rate went wrong" was (the extras added two passes' worth per frame, and only the
//     numerator was being put back).
//     0x17CE8F0  Supervisor::unk198, the rounded frame rate it works out (0x447122)
//
// The whole 0x17CF2A0..0x17CF4C4 block holds only those (nothing else in the executable reads or
// writes any of it), and the supervisor fields sit outside it, so that is what is saved and put
// back. The list of what the function writes is short enough to check: every absolute address it
// stores to is in the block above, or one of 0x17CE8E8, 0x17CE8EC and 0x17CE8F0.
struct Th8FpsState {
    unsigned char block[0x224];
    float lag_numerator;
    float lag_denominator;
    short rounded_rate;
};

static void th8_fps_state_save(Th8FpsState* state) {
    memcpy(state->block, (void*)0x017CF2A0, sizeof(state->block));
    state->lag_numerator = *(float*)0x017CE8E8;
    state->lag_denominator = *(float*)0x017CE8EC;
    state->rounded_rate = *(short*)0x017CE8F0;
}

static void th8_fps_state_restore(const Th8FpsState* state) {
    memcpy((void*)0x017CF2A0, state->block, sizeof(state->block));
    *(float*)0x017CE8E8 = state->lag_numerator;
    *(float*)0x017CE8EC = state->lag_denominator;
    *(short*)0x017CE8F0 = state->rounded_rate;
}

// Where the user's tool builds its frame and where it draws it (see tool_state.h). thprac's th08
// module hooks the return of Chain::RunCalcChain (0x43CB37) with its "th08_update" hook to build
// its overlay frame and the return of Chain::RunDrawChain (0x43CC45) with its "th08_render" hook to
// draw it; both are plain `ret`s, so the defaults are right for them.
static unsigned char* th8_tool_frame_address = (unsigned char*)0x0043CB37;

static unsigned char* th8_tool_draw_address = (unsigned char*)0x0043CC45;

// The background's colour tint: g_Background is at 0x4E4030, its tint colour at +0x6468 and the
// "enabled" word at +0x646C. The draw pass applies the tint the ECL set and then resets the colour
// to 0x80808080 (0x4093be..0x4093dc), so an extra pass would apply the default grey instead of the
// illusion tint and the background would flash between the two.
static DWORD* const th8_background_tint = (DWORD*)0x004EA498;

static DWORD* const th8_background_tint_enabled = (DWORD*)0x004EA49C;

static DWORD th8_scene_tint;

static DWORD th8_scene_tint_enabled;

static DWORD th8_scene_tint_after;

static DWORD th8_scene_tint_enabled_after;

// Runs where the game's own draw pass starts: remembers what the scene is drawn with, watches for
// the tool's frame (its overlay is built by now, from the calc chain's return, and drawn on the
// return of the chain below), and then draws exactly the way the game always did.
void __fastcall Th8FullRedraw::Render(void* chain) {
    IDirect3DDevice8* device = th8_device();
    if (device != nullptr) {
        device->GetViewport(&th8_scene_viewport);
        th8_scene_transforms = SUCCEEDED(device->GetTransform(D3DTS_VIEW, &th8_scene_view)) &&
                               SUCCEEDED(device->GetTransform(D3DTS_PROJECTION, &th8_scene_projection));
    }

    // The screen shake this pass is about to draw with (see th8_scene_shake)
    if (*th8_anm_manager != nullptr) {
        th8_scene_shake[0] = *(float*)((char*)*th8_anm_manager + 0x1C);
        th8_scene_shake[1] = *(float*)((char*)*th8_anm_manager + 0x20);
    }

    // The tint this pass is about to apply (see th8_background_tint)
    th8_scene_tint = *th8_background_tint;
    th8_scene_tint_enabled = *th8_background_tint_enabled;

    ToolState::WatchFrameReady(th8_tool_frame_address, th8_tool_draw_address);

    // The frame's own pass (the extras run this hook as well, and their positions are the same ones
    // this frame already measured)
    if (!th8_drew_frame) {
        th8_player_measure();
        th8_shots_measure();
        th8_familiars_measure();
        th8_lasers_measure();
    }

    th8_drew_frame = true;
    th8_run_draw_chain(chain);
    th8_scene_tint_after = *th8_background_tint;
    th8_scene_tint_enabled_after = *th8_background_tint_enabled;
}

// One extra presentation of the frame: the render block the game runs, once more, so the state the
// game is in is drawn and presented again.
//
// t is where this presentation sits between the game's own one and the next one, i.e. how far the
// objects it draws are moved forward; t = 0 is the state the game's own presentation showed. The
// stage 1 code projects the objects forward by it.
static void prepare8(IDirect3DDevice8* device) {
    // Put back what the scene was drawn with (see Th8FullRedraw::Render)
    if (th8_scene_transforms) {
        device->SetTransform(D3DTS_VIEW, &th8_scene_view);
        device->SetTransform(D3DTS_PROJECTION, &th8_scene_projection);
    }
    if (th8_scene_viewport.Width != 0)
        device->SetViewport(&th8_scene_viewport);

    // The shake the frame's own pass drew with (the HUD pass zeroed it before that pass ended - see
    // th8_scene_shake)
    if (*th8_anm_manager != nullptr) {
        *(float*)((char*)*th8_anm_manager + 0x1C) = th8_scene_shake[0];
        *(float*)((char*)*th8_anm_manager + 0x20) = th8_scene_shake[1];
    }

    // The block itself, in the order the game runs it (0x441FC8..0x442022)
    th8_clear_vertex_buffer(*th8_anm_manager);
    *th8_fog_state = 0xFF;
    th8_disable_fog(th8_supervisor);
}

// th09
static unsigned char* th9_anm_manager() {
    return *(unsigned char**)0x004DC550;
}

static IDirect3DDevice8* th9_device() {
    return *(IDirect3DDevice8**)0x004B3108;
}

static const unsigned int th9_engine = 0x004B3100;

static const unsigned int th9_engine_size = 0x7B0;

static const unsigned int th9_effect_vms = 0x004B38B0;

static const unsigned int th9_effect_vm_size = 0x2A4;

static const unsigned int th9_effect_vm_count = 3;

static const unsigned int th9_text_manager = 0x004CE458;

static const unsigned int th9_text_manager_size = 0xC900;

static const unsigned int th9_bgscroll_size = 0x65C4;

static const unsigned int th9_anm_texture = 0x12880;

static const unsigned int th9_anm_counters = 0x14;

static const unsigned int th9_anm_vertex_count = 0x128E4;

static const unsigned int th9_anm_vertex_pointer1 = 0x2B28E8;

static const unsigned int th9_anm_vertex_pointer2 = 0x2B28EC;

struct Th9AnmState {
    unsigned int texture;
    unsigned int counter14;
    unsigned int counter18;
    unsigned char blend_caches[4];
    unsigned int vertex_count;
    unsigned int vertex_pointer1;
    unsigned int vertex_pointer2;
    float shake_x;
    float shake_y;
};

struct Th9FpsState {
    unsigned int draw_count;       // 0x4B42CC
    unsigned int window_ms;        // 0x4B42C4
    unsigned int window_valid;     // 0x4B42C8
    unsigned int qpc_frequency;    // 0x4B3844
    unsigned int measured_count;   // 0x4B42B8
    unsigned int perf_low;         // 0x4B42BC
    unsigned int perf_high;        // 0x4B42C0
    float lag_amount;              // 0x4B36C4
    float lag_total;               // 0x4B36C0
    short rounded_rate;            // 0x4B36C8
    unsigned char fps_text[0x100];  // 0x4B40B8
    unsigned char text_buffer[0x100]; // 0x4B41B8
};

struct Th9DrawState {
    // The three per-field shake offsets live at 0x4B3260 + side * 0xF0, inside the
    // engine object this block already covers. AnmManager's global shake offset is
    // outside that object and is stored in Th9AnmState.
    unsigned char engine[th9_engine_size];
    void* manager;
    unsigned char effects[th9_effect_vm_count * th9_effect_vm_size];
    unsigned char text[th9_text_manager_size];
    unsigned char bgscroll[2][th9_bgscroll_size];
    void* bgscroll_object[2];
    void* bgscroll_data[2];
    void* player_object[2];
    void* bullet_object[2];
    Th9AnmState anm;
    Th9FpsState fps;
};

static Th9DrawState th9_draw_state;

static Th9DrawState th9_live_state;

static void th9_fps_state_save(Th9FpsState* state) {
    state->draw_count = *(unsigned int*)0x004B42CC;
    state->window_ms = *(unsigned int*)0x004B42C4;
    state->window_valid = *(unsigned int*)0x004B42C8;
    state->qpc_frequency = *(unsigned int*)0x004B3844;
    state->measured_count = *(unsigned int*)0x004B42B8;
    state->perf_low = *(unsigned int*)0x004B42BC;
    state->perf_high = *(unsigned int*)0x004B42C0;
    state->lag_amount = *(float*)0x004B36C4;
    state->lag_total = *(float*)0x004B36C0;
    state->rounded_rate = *(short*)0x004B36C8;
    memcpy(state->fps_text, (void*)0x004B40B8, sizeof(state->fps_text));
    memcpy(state->text_buffer, (void*)0x004B41B8, sizeof(state->text_buffer));
}

static void th9_fps_state_restore(const Th9FpsState* state) {
    *(unsigned int*)0x004B42CC = state->draw_count;
    *(unsigned int*)0x004B42C4 = state->window_ms;
    *(unsigned int*)0x004B42C8 = state->window_valid;
    *(unsigned int*)0x004B3844 = state->qpc_frequency;
    *(unsigned int*)0x004B42B8 = state->measured_count;
    *(unsigned int*)0x004B42BC = state->perf_low;
    *(unsigned int*)0x004B42C0 = state->perf_high;
    *(float*)0x004B36C4 = state->lag_amount;
    *(float*)0x004B36C0 = state->lag_total;
    *(short*)0x004B36C8 = state->rounded_rate;
    memcpy((void*)0x004B40B8, state->fps_text, sizeof(state->fps_text));
    memcpy((void*)0x004B41B8, state->text_buffer, sizeof(state->text_buffer));
}

static void th9_snapshot_save(Th9DrawState* state) {
    memcpy(state->engine, (void*)th9_engine, sizeof(state->engine));
    memcpy(state->effects, (void*)th9_effect_vms, sizeof(state->effects));
    memcpy(state->text, (void*)th9_text_manager, sizeof(state->text));
    for (int side = 0; side < 2; side++) {
        unsigned char* background = th9_bgscroll(side);
        state->bgscroll_object[side] = background;
        state->bgscroll_data[side] = th9_bgscroll_data(side);
        state->player_object[side] = th9_player(side);
        state->bullet_object[side] = th9_bullet_manager(side);
        if (background != nullptr)
            memcpy(state->bgscroll[side], background, th9_bgscroll_size);
        else
            memset(state->bgscroll[side], 0, th9_bgscroll_size);
    }

    unsigned char* anm = th9_anm_manager();
    state->manager = anm;
    if (anm != nullptr) {
        state->anm.texture = *(unsigned int*)(anm + th9_anm_texture);
        state->anm.counter14 = *(unsigned int*)(anm + th9_anm_counters);
        state->anm.counter18 = *(unsigned int*)(anm + th9_anm_counters + 4);
        memcpy(state->anm.blend_caches, anm + 0x12884, sizeof(state->anm.blend_caches));
        state->anm.vertex_count = *(unsigned int*)(anm + th9_anm_vertex_count);
        state->anm.vertex_pointer1 = *(unsigned int*)(anm + th9_anm_vertex_pointer1);
        state->anm.vertex_pointer2 = *(unsigned int*)(anm + th9_anm_vertex_pointer2);
        state->anm.shake_x = *(float*)(anm + 0x1C);
        state->anm.shake_y = *(float*)(anm + 0x20);
    } else {
        memset(&state->anm, 0, sizeof(state->anm));
    }

    th9_fps_state_save(&state->fps);
}

static void th9_snapshot_restore(const Th9DrawState* state) {
    // The loader owns the thread handle, id, stop request and status.
    memcpy((void*)th9_engine, state->engine, 8);
    memcpy((void*)(th9_engine + 12), state->engine + 12, 0x6AC - 12);
    memcpy((void*)(th9_engine + 0x6C0), state->engine + 0x6C0, sizeof(state->engine) - 0x6C0);
    memcpy((void*)th9_effect_vms, state->effects, sizeof(state->effects));
    memcpy((void*)th9_text_manager, state->text, sizeof(state->text));
    for (int side = 0; side < 2; side++) {
        unsigned char* background = th9_bgscroll(side);
        if (background != nullptr &&
            background == state->bgscroll_object[side] &&
            th9_bgscroll_data(side) == state->bgscroll_data[side] &&
            state->bgscroll_data[side] != nullptr)
            memcpy(background, state->bgscroll[side], th9_bgscroll_size);
    }

    unsigned char* anm = th9_anm_manager();
    if (anm && anm == state->manager) {
        *(unsigned int*)(anm + th9_anm_texture) = state->anm.texture;
        *(unsigned int*)(anm + th9_anm_counters) = state->anm.counter14;
        *(unsigned int*)(anm + th9_anm_counters + 4) = state->anm.counter18;
        memcpy(anm + 0x12884, state->anm.blend_caches, sizeof(state->anm.blend_caches));
        *(unsigned int*)(anm + th9_anm_vertex_count) = state->anm.vertex_count;
        *(unsigned int*)(anm + th9_anm_vertex_pointer1) = state->anm.vertex_pointer1;
        *(unsigned int*)(anm + th9_anm_vertex_pointer2) = state->anm.vertex_pointer2;
        *(float*)(anm + 0x1C) = state->anm.shake_x;
        *(float*)(anm + 0x20) = state->anm.shake_y;
    }

    th9_fps_state_restore(&state->fps);
}

static auto th9_run_draw_chain = (int(__thiscall*)(void*))0x0042C7E0;

static auto th9_reset_vertex_buffer = (void(__thiscall*)(void*))0x00439680;

static auto th9_flush_vertex_buffer = (int(__thiscall*)(void*))0x004396A0;

static auto th9_reset_render_state = (int(__thiscall*)(void*))0x0042FF00;

static auto th9_select_view = (int(__thiscall*)(void*, int))0x00403D90;

struct Th9D3DState {
    DWORD block;
    bool has_block;
    D3DVIEWPORT8 viewport;
    bool has_viewport;
};

static void th9_d3d_state_save(IDirect3DDevice8* device, Th9D3DState* state) {
    state->block = 0;
    state->has_block = false;
    if (SUCCEEDED(device->CreateStateBlock(D3DSBT_ALL, &state->block))) {
        if (SUCCEEDED(device->CaptureStateBlock(state->block)))
            state->has_block = true;
        else
            device->DeleteStateBlock(state->block);
    }
    if (!state->has_block)
        ++th9_d3d_state_failures;
    state->has_viewport = SUCCEEDED(device->GetViewport(&state->viewport));
}

static void th9_d3d_state_restore(IDirect3DDevice8* device, const Th9D3DState* state) {
    if (state->has_block) {
        device->ApplyStateBlock(state->block);
        device->DeleteStateBlock(state->block);
    }
    if (state->has_viewport)
        device->SetViewport(&state->viewport);
}

// sub_4316B0 both measures the frame rate and draws the FPS text. An extra pass may not skip
// the whole function: doing that leaves the text out of the extra presentations and the line
// looks faded. Hold the measurement window at zero instead, so the function still draws the
// text the game frame just produced.
static void th9_fps_window_hold() {
    if (*(unsigned int*)0x004B3844 != 0) {
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        *(LARGE_INTEGER*)0x004B42BC = now;
    } else {
        *(unsigned int*)0x004B42C4 = timeGetTime();
        *(unsigned int*)0x004B42C8 |= 1;
    }
}

static int* th9_thprac_progress;

static void* th9_thprac_render;

static DWORD th9_thprac_next_lookup;

static bool th9_thprac_unsupported;

static bool th9_thprac_frame_ready;

static bool th9_resolve_thprac() {
    if (th9_thprac_progress != nullptr)
        return true;
    if (th9_thprac_unsupported)
        return false;

    const DWORD now = GetTickCount();
    if (th9_thprac_next_lookup != 0 && (LONG)(now - th9_thprac_next_lookup) < 0)
        return false;
    th9_thprac_next_lookup = now + 1000;

    unsigned char* base = (unsigned char*)ToolState::ModuleBase();
    if (base == nullptr)
        return false;

    const IMAGE_DOS_HEADER* dos = (const IMAGE_DOS_HEADER*)base;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) {
        th9_thprac_unsupported = true;
        return false;
    }
    const IMAGE_NT_HEADERS* nt = (const IMAGE_NT_HEADERS*)(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) {
        th9_thprac_unsupported = true;
        return false;
    }

    // The two layouts are the rueee thprac.exe and the twc thprac32.dll built from the same
    // source. Their GameGuiProgress / GameGuiRender offsets are PDB symbols, not disassembly.
    switch (nt->OptionalHeader.SizeOfImage) {
    case 0x2B0000:
        th9_thprac_progress = (int*)(base + 0x284C48);
        th9_thprac_render = base + 0x067FA0;
        break;
    case 0x4CF000:
        th9_thprac_progress = (int*)(base + 0x395728);
        th9_thprac_render = base + 0x075290;
        break;
    default:
        th9_thprac_unsupported = true;
        printf("th09 thprac build is not a supported thprac.exe or thprac32.dll; overlay redraw is left alone\n");
        return false;
    }
    return true;
}

static void th9_draw_thprac_overlay() {
    if (!th9_thprac_frame_ready || !th9_resolve_thprac())
        return;

    // GameGuiRender only draws when GameGuiProgress is 2, and clears it afterwards.
    *th9_thprac_progress = 2;
    ((void(__cdecl*)(int))th9_thprac_render)(0);
}

static bool th9_loading() {
    return *(volatile DWORD*)0x004B37BC == 1;
}

bool Th9FullRedraw::Ready() {
    if (!th9_drew_frame || th9_loading() || !th9_device() ||
        th9_device() != *(IDirect3DDevice8**)(th9_draw_state.engine + 8) ||
        !th9_draw_state.manager || th9_anm_manager() != th9_draw_state.manager)
        return false;
    for (int side = 0; side < 2; side++) {
        unsigned char* background = th9_bgscroll(side);
        if (background != th9_draw_state.bgscroll_object[side])
            return false;
        if (th9_player(side) != th9_draw_state.player_object[side] ||
            th9_bullet_manager(side) != th9_draw_state.bullet_object[side])
            return false;
        if (th9_bgscroll_data(side) != th9_draw_state.bgscroll_data[side])
            return false;
    }
    return true;
}

int __fastcall Th9FullRedraw::Render(void* chain) {
    if (th9_resolve_thprac())
        th9_thprac_frame_ready = *th9_thprac_progress == 2;
    const bool capture = !th9_loading() && (Config::Interpolation || Config::InterpolationFPS);
    if (capture)
        th9_snapshot_save(&th9_draw_state);
    const int result = th9_run_draw_chain(chain);
    ++th9_diag_draw_calls;
    th9_drew_frame = capture;
    return result;
}

// th09.5
static unsigned char* th95_chain = (unsigned char*)0x004BE3C8;

static auto th95_reset_vertex_buffer = (void(__fastcall*)(void*))0x0043F2B0;

static auto th95_flush_vertex_buffer = (void(__fastcall*)(void*))0x0043F2F0;

static auto th95_disable_fog = (int(__fastcall*)(void*))0x00425520;

static auto th95_run_draw_chain = (int(__fastcall*)(void*))0x00418DA0;

static void th95_capture_game_draw_state();

struct Th95SceneState {
    struct BackgroundVmDrawState {
        float position[3];
        float scale[2];
    };

    D3DVIEWPORT8 device_viewport;
    D3DMATRIX device_view;
    D3DMATRIX device_projection;
    D3DMATRIX device_world[4];
    D3DMATRIX device_texture[8];
    bool has_transforms;
    bool has_world[4];
    bool has_texture[8];

    // 423440, the first calc callback, resets AnmManager's currentTexture at +0x1760, the draw
    // cache bytes at +0x1764..+0x1768, the colour fields below, and the camera translation used by
    // 43ECD0 at +0x20/+0x24. The vertex-buffer cache is at +0x17C4.
    //
    // The screenshot request ids at +0x08/+0x0C are deliberately not part of this snapshot.
    // 421D00 consumes those two ids immediately after the game's Present and writes -1 to both.
    // Putting the pre-Present values back for an extra would make the next game Present copy the
    // live screen into the same photo slots again. The draw itself never changes these ids.
    unsigned char anm_head_before_requests[0x08];
    unsigned char anm_head_after_requests[0x18];
    unsigned char anm_draw_cache[0x10];
    unsigned int anm_vertex_buffer_cache;

    // Screen shake output from the ScreenInf effects (436DD0, kinds 1 and 7).
    float shake_x;
    float shake_y;

    // BackGroundInf is the 0x201C-byte object allocated by 4020C0 at 0x4BDD90. Do not copy the
    // whole object: its head contains the stage-data allocation and layer pointers, and its tail
    // contains Anm resources and chain nodes. Restoring those stale pointers crashes the next stage
    // load. The draw callback 402F60 writes only these fields in each of the eight VMs at +0xF8.
    unsigned char background_state[0x20];
    BackgroundVmDrawState background_vm[8];

    // 404B10 selects one of the 0xF0-byte viewport/camera layers, stores its pointer at window+0x3C4
    // and its index at +0x3C8, then calls 425910 to build the matrices and call SetViewport.
    void* view_layer;
    unsigned int view_layer_index;

    // 4235D0 advances the "Press Shot Button" HUD counter at window+0x714 and changes the text
    // pipeline globals at 0x4B1FE4..0x4B1FF4. An extra draw has to start from the same values as
    // the game's own draw and put the live values back afterwards.
    int shutter_prompt_frame;
    int shutter_text_colour;
    float shutter_text_scale_x;
    float shutter_text_scale_y;
    unsigned int shutter_text_x;
    unsigned int shutter_text_y;

    bool captured;
};

static Th95SceneState th95_scene;

static void th95_capture_scene_state(Th95SceneState* state) {
    IDirect3DDevice8* device = th95_device();
    void* anm = th95_anm_manager != nullptr ? *th95_anm_manager : nullptr;
    unsigned char* background = *(unsigned char**)0x004BDD90;

    state->captured = device != nullptr;
    state->has_transforms = false;
    memset(state->has_world, 0, sizeof(state->has_world));
    memset(state->has_texture, 0, sizeof(state->has_texture));
    if (device != nullptr) {
        device->GetViewport(&state->device_viewport);
        state->has_transforms =
            SUCCEEDED(device->GetTransform(D3DTS_VIEW, &state->device_view)) &&
            SUCCEEDED(device->GetTransform(D3DTS_PROJECTION, &state->device_projection));
        for (unsigned int i = 0; i < 4; ++i) {
            state->has_world[i] = SUCCEEDED(
                device->GetTransform(D3DTS_WORLDMATRIX(i), &state->device_world[i]));
        }
        for (unsigned int i = 0; i < 8; ++i) {
            state->has_texture[i] = SUCCEEDED(
                device->GetTransform((D3DTRANSFORMSTATETYPE)(D3DTS_TEXTURE0 + i),
                                     &state->device_texture[i]));
        }

    }

    if (anm != nullptr) {
        memcpy(state->anm_head_before_requests, anm,
               sizeof(state->anm_head_before_requests));
        memcpy(state->anm_head_after_requests, (unsigned char*)anm + 0x10,
               sizeof(state->anm_head_after_requests));
        memcpy(state->anm_draw_cache, (unsigned char*)anm + 0x1760,
               sizeof(state->anm_draw_cache));
        state->anm_vertex_buffer_cache =
            *(unsigned int*)((unsigned char*)anm + 0x17C4);
    }

    state->shake_x = *(float*)0x004C493C;
    state->shake_y = *(float*)0x004C4940;

    if (background != nullptr)
    {
        memcpy(state->background_state, background + 0x175C,
               sizeof(state->background_state));
        for (unsigned int i = 0; i < 8; ++i) {
            unsigned char* vm = background + 0xF8 + i * 0x2CC;
            memcpy(state->background_vm[i].position, vm + 0x154, sizeof(float) * 3);
            memcpy(state->background_vm[i].scale, vm + 0x30, sizeof(float) * 2);
        }
    }

    state->view_layer = *(void**)(th95_game_window + 0x3C4);
    state->view_layer_index = *(unsigned int*)(th95_game_window + 0x3C8);
    state->shutter_prompt_frame = *(int*)(th95_game_window + 0x714);
    state->shutter_text_colour = *(int*)0x004B1FEC;
    state->shutter_text_scale_x = *(float*)0x004B1FF0;
    state->shutter_text_scale_y = *(float*)0x004B1FF4;
    state->shutter_text_x = *(unsigned int*)0x004B1FE4;
    state->shutter_text_y = *(unsigned int*)0x004B1FE8;
}

static void th95_restore_scene_state(const Th95SceneState* state) {
    IDirect3DDevice8* device = th95_device();
    void* anm = th95_anm_manager != nullptr ? *th95_anm_manager : nullptr;
    unsigned char* background = *(unsigned char**)0x004BDD90;

    if (state->captured && device != nullptr) {
        device->SetViewport(&state->device_viewport);
        if (state->has_transforms) {
            device->SetTransform(D3DTS_VIEW, &state->device_view);
            device->SetTransform(D3DTS_PROJECTION, &state->device_projection);
        }
        for (unsigned int i = 0; i < 4; ++i) {
            if (state->has_world[i])
                device->SetTransform(D3DTS_WORLDMATRIX(i), &state->device_world[i]);
        }
        for (unsigned int i = 0; i < 8; ++i) {
            if (state->has_texture[i]) {
                device->SetTransform((D3DTRANSFORMSTATETYPE)(D3DTS_TEXTURE0 + i),
                                     &state->device_texture[i]);
            }
        }
    }

    if (anm != nullptr) {
        memcpy(anm, state->anm_head_before_requests,
               sizeof(state->anm_head_before_requests));
        memcpy((unsigned char*)anm + 0x10, state->anm_head_after_requests,
               sizeof(state->anm_head_after_requests));
        memcpy((unsigned char*)anm + 0x1760, state->anm_draw_cache,
               sizeof(state->anm_draw_cache));
        *(unsigned int*)((unsigned char*)anm + 0x17C4) =
            state->anm_vertex_buffer_cache;
    }

    if (background != nullptr)
    {
        memcpy(background + 0x175C, state->background_state,
               sizeof(state->background_state));
        for (unsigned int i = 0; i < 8; ++i) {
            unsigned char* vm = background + 0xF8 + i * 0x2CC;
            memcpy(vm + 0x154, state->background_vm[i].position, sizeof(float) * 3);
            memcpy(vm + 0x30, state->background_vm[i].scale, sizeof(float) * 2);
        }
    }

    *(float*)0x004C493C = state->shake_x;
    *(float*)0x004C4940 = state->shake_y;

    *(void**)(th95_game_window + 0x3C4) = state->view_layer;
    *(unsigned int*)(th95_game_window + 0x3C8) = state->view_layer_index;
    *(int*)(th95_game_window + 0x714) = state->shutter_prompt_frame;
    *(int*)0x004B1FEC = state->shutter_text_colour;
    *(float*)0x004B1FF0 = state->shutter_text_scale_x;
    *(float*)0x004B1FF4 = state->shutter_text_scale_y;
    *(unsigned int*)0x004B1FE4 = state->shutter_text_x;
    *(unsigned int*)0x004B1FE8 = state->shutter_text_y;
}

// The game's own frame rate is counted from the draw chain:
//
//     423840 (draw priority 30) increments window+0x788
//     423790 (draw priority 23) calls 424720 and formats "%2.1ffps"
//
// 424720 works over +0x788, the lag numerator/denominator at +0x78C/+0x794, the value at +0x79C,
// dbl_4C4E30/dword_4C4E2C, the frame markers at 4C461C..4C4634, Frequency and game flags. PhotoInf
// records 100 - numerator/denominator*100 at 42B6F5..42B714, so a corrupted denominator changes the
// slow rate stored with a photo as well as the game's own FPS text. This state is saved around each
// extra pass and restored bit for bit.
struct Th95FpsState {
    unsigned int draw_pass_count;   // 0x4C4DF8, window+0x788
    double lag_numerator;           // 0x4C4DFC, window+0x78C
    double lag_denominator;         // 0x4C4E04, window+0x794
    float frame_rate;               // 0x4C4E0C, window+0x79C

    double fps_window_start;        // dbl_4C4E30
    unsigned int over_65_windows;   // dword_4C4E2C
    double frame_marker_base;       // dbl_4C4634
    double frame_marker_a;          // dbl_4C462C
    double frame_marker_b;          // dbl_4C461C
    double frame_marker_c;          // dbl_4C4624
    LARGE_INTEGER frequency;        // Frequency, 0x4C45FC
    unsigned int game_manager_flags;
    int text_colour;                // dword_4B1FEC
};

static void th95_fps_state_save(Th95FpsState* state) {
    unsigned char* game_manager = *(unsigned char**)0x004BDEC8;

    state->draw_pass_count = *(unsigned int*)0x004C4DF8;
    state->lag_numerator = *(double*)0x004C4DFC;
    state->lag_denominator = *(double*)0x004C4E04;
    state->frame_rate = *(float*)0x004C4E0C;

    state->fps_window_start = *(double*)0x004C4E30;
    state->over_65_windows = *(unsigned int*)0x004C4E2C;
    state->frame_marker_base = *(double*)0x004C4634;
    state->frame_marker_a = *(double*)0x004C462C;
    state->frame_marker_b = *(double*)0x004C461C;
    state->frame_marker_c = *(double*)0x004C4624;
    state->frequency = *(LARGE_INTEGER*)0x004C45FC;
    state->game_manager_flags = game_manager != nullptr ? *(unsigned int*)(game_manager + 0xFC) : 0;
    state->text_colour = *(int*)0x004B1FEC;
}

static void th95_fps_state_restore(const Th95FpsState* state) {
    unsigned char* game_manager = *(unsigned char**)0x004BDEC8;

    *(unsigned int*)0x004C4DF8 = state->draw_pass_count;
    *(double*)0x004C4DFC = state->lag_numerator;
    *(double*)0x004C4E04 = state->lag_denominator;
    *(float*)0x004C4E0C = state->frame_rate;

    *(double*)0x004C4E30 = state->fps_window_start;
    *(unsigned int*)0x004C4E2C = state->over_65_windows;
    *(double*)0x004C4634 = state->frame_marker_base;
    *(double*)0x004C462C = state->frame_marker_a;
    *(double*)0x004C461C = state->frame_marker_b;
    *(double*)0x004C4624 = state->frame_marker_c;
    *(LARGE_INTEGER*)0x004C45FC = state->frequency;
    if (game_manager != nullptr)
        *(unsigned int*)(game_manager + 0xFC) = state->game_manager_flags;
    *(int*)0x004B1FEC = state->text_colour;
}

static void th95_capture_game_draw_state() {
    th95_capture_scene_state(&th95_scene);
    th95_bullets_measure();
    th95_lasers_measure();
    th95_player_measure();
}

// The game's RunDrawChain call. This is the first point in a game frame after the calculation
// chain and before any draw callback, so it is also where the measured bullet/laser step and the
// state the scene is about to be drawn with are sampled.
int __fastcall Th95FullRedraw::Render(void* chain) {
    if (!th95_drew_frame)
        th95_capture_game_draw_state();

    int result = th95_run_draw_chain(chain);
    th95_drew_frame = true;
    return result;
}

static bool th95_draw_thprac_overlay(IDirect3DDevice8* device) {
    (void)device;
    unsigned char* base = th95_find_thprac_module();
    if (base == nullptr)
        return false;

    // mov eax, [base+0x395670]
    if (base[0x02A4C0] != 0xA1 ||
        *(DWORD*)(base + 0x02A4C1) != (DWORD)(size_t)(base + 0x395670)) {
        ++th95_thprac_get_draw_signature_mismatches;
        return false;
    }
    void* thprac_device8 = *(void**)(base + 0x4470C0);
    void* thprac_device9 = *(void**)(base + 0x446F90);
    if (thprac_device8 == nullptr && thprac_device9 == nullptr) {
        ++th95_thprac_device_null;
        return false;
    }

    auto get_draw_data = (void*(__cdecl*)())(base + 0x02A4C0);

    void* draw_data = get_draw_data();
    if (draw_data == nullptr) {
        ++th95_thprac_draw_data_null;
        return false;
    }

    if (thprac_device8 != nullptr) {
        // sub esp, 28h; mov eax, [base+0x38CAC0]
        if (base[0x08CDB0] != 0x83 || base[0x08CDB1] != 0xEC ||
            base[0x08CDB2] != 0x28 || base[0x08CDB3] != 0xA1 ||
            *(DWORD*)(base + 0x08CDB4) != (DWORD)(size_t)(base + 0x38CAC0) ||
            // sub esp, 30h; mov eax, [base+0x38CAC0]
            base[0x08D200] != 0x83 || base[0x08D201] != 0xEC ||
            base[0x08D202] != 0x30 || base[0x08D203] != 0xA1 ||
            *(DWORD*)(base + 0x08D204) != (DWORD)(size_t)(base + 0x38CAC0)) {
            ++th95_thprac_dx8_signature_mismatches;
            return false;
        }

        auto check_device = (void(__cdecl*)(IDirect3DDevice8*))(base + 0x08CDB0);
        auto render_draw_data = (void(__cdecl*)(void*))(base + 0x08D200);
        check_device(device);
        render_draw_data(draw_data);
    } else {
        // mov eax, [base+0x446F90] at ImplDX9Check
        if (base[0x089640] != 0xA1 ||
            *(DWORD*)(base + 0x089641) != (DWORD)(size_t)(base + 0x446F90) ||
            // sub esp, 7Ch; mov eax, [base+0x38CAC0] at ImplDX9RenderDrawData
            base[0x0898C0] != 0x83 || base[0x0898C1] != 0xEC ||
            base[0x0898C2] != 0x7C || base[0x0898C3] != 0xA1 ||
            *(DWORD*)(base + 0x0898C4) != (DWORD)(size_t)(base + 0x38CAC0)) {
            ++th95_thprac_dx9_signature_mismatches;
            return false;
        }

        auto check_device = (void(__cdecl*)(void*))(base + 0x089640);
        auto render_draw_data = (void(__cdecl*)(void*))(base + 0x0898C0);
        check_device(thprac_device9);
        render_draw_data(draw_data);
    }
    ++th95_thprac_redraws;
    return true;
}

namespace {
struct Live9 {
    Th9D3DState d3d_state;
    bool Save(IDirect3DDevice8* device) {
        th9_d3d_state_save(device, &d3d_state);
        if (!d3d_state.has_block)
            return false;
        // The game's own pass has already ended. Start the repeat from the state captured immediately
        // before its draw chain, then put the live state back afterwards.
        th9_snapshot_save(&th9_live_state);
        th9_snapshot_restore(&th9_draw_state);
        th9_fps_state_restore(&th9_live_state.fps);
        th9_fps_window_hold();
        return true;
    }
    void Restore(IDirect3DDevice8* device) {
        th9_d3d_state_restore(device, &d3d_state);
        th9_snapshot_restore(&th9_live_state);
    }
};

static void prepare9(IDirect3DDevice8* device, unsigned char* anm) {
    th9_reset_vertex_buffer(anm);
    // The original EndScene path unbound stage 0. Force the first sprite
    // through the SetTexture branch at 0x43A43F, as for th08.
    *(void**)(anm + th9_anm_texture) = nullptr;
    *(unsigned int*)0x004B3894 = 0xFF;
    th9_select_view((void*)th9_engine, 2);
    th9_reset_render_state((void*)th9_engine);
}

struct Live95 {
    Th95SceneState live_scene;
    Th95FpsState live_fps;
    bool Save(IDirect3DDevice8* device) {
        // Keep the live post-Present state. The extra pass starts from the state captured immediately
        // before the game's own draw, so the same callbacks produce the same background and HUD, and
        // puts the live state back afterwards.
        th95_capture_scene_state(&live_scene);
        th95_fps_state_save(&live_fps);
        th95_restore_scene_state(&th95_scene);
        th95_fps_state_restore(&live_fps);
        return true;
    }
    void Restore(IDirect3DDevice8* device) {
        th95_fps_state_restore(&live_fps);
        th95_restore_scene_state(&live_scene);
    }
};

static void prepare95(IDirect3DDevice8* device, void* anm) {
    th95_reset_vertex_buffer(anm);
    *(unsigned int*)0x004C4DD8 = 0xFF;
    th95_disable_fog(th95_game_window);

    // The scene's original pass finished with its depth buffer populated. A repeated background
    // draw at equal depth can be rejected and leave the previous menu frame visible, so begin the
    // extra pass from the same empty depth buffer the game's own pass started with.
    device->Clear(0, nullptr, D3DCLEAR_ZBUFFER, 0, 1.0f, 0);
}

// th06 and th07 own BeginScene/EndScene inside their draw pass. th08 runs
// the same projection sequence but hands the scene lifetime to the caller.
struct SpritePass {
    void (*prepare)(IDirect3DDevice8*);
    void (*project)(float, bool, bool, bool);
    void (*draw)(float, bool);
    void (*restore)(bool, bool, bool);
    bool owns_scene;
    const unsigned char* time_stopped;
};

static void draw6(float, bool) {
    Th6FpsState fps;
    th6_fps_state_save(&fps);
    const int fade = FullRedraw::BeginMenuFade6();
    th6_draw_pass();
    FullRedraw::EndMenuFade6(fade);
    th6_fps_state_restore(&fps);
}

static void draw7(float, bool) {
    Th7FpsState fps;
    th7_fps_state_save(&fps);
    th7_draw_pass();
    th7_fps_state_restore(&fps);
}

static void draw8(float t, bool body) {
    // The game writes sprite positions during its draw and clears the tint.
    // Feed the sprite hook only while that chain is live.
    th8_extra_t = body ? t : 0.0f;
    *th8_background_tint = th8_scene_tint;
    *th8_background_tint_enabled = th8_scene_tint_enabled;
    Th8FpsState fps;
    th8_fps_state_save(&fps);
    th8_run_draw_chain(th8_chain);
    th8_fps_state_restore(&fps);
    *th8_background_tint = th8_scene_tint_after;
    *th8_background_tint_enabled = th8_scene_tint_enabled_after;
    th8_extra_t = 0.0f;
}

static void sprites(IDirect3DDevice8* device, float t, const SpritePass& pass) {
    if (!pass.owns_scene)
        device->BeginScene();
    pass.prepare(device);
    ToolState::ReadyToDraw();
    if (!pass.owns_scene)
        th8_forget_anm_texture();
    const bool bullets = Config::InterpolateBulletsAndLasers != FALSE;
    const bool body = Config::InterpolatePlayerBody && (!pass.time_stopped || !*pass.time_stopped);
    const bool shots = Config::InterpolatePlayerShots != FALSE;
    pass.project(t, bullets, body, shots);
    pass.draw(t, body);
    pass.restore(bullets, body, shots);
    if (!pass.owns_scene) {
        th8_flush_vertex_buffer(*th8_anm_manager);
        device->SetTexture(0, nullptr);
        device->EndScene();
    }
}

// th09 and th09.5 need a second, live snapshot around the whole pass.
// The original callback ABIs and state sizes differ, so keep them typed.
template<class Live, class Manager, class Prepare, class Draw, class Flush, class Overlay>
bool snapshot_pass(IDirect3DDevice8* device, Manager anm, Prepare prepare,
    Draw draw, Flush flush, Overlay overlay) {
    if (!device || !anm)
        return false;
    Live live;
    if (!live.Save(device))
        return false;
    if (FAILED(device->BeginScene())) {
        live.Restore(device);
        return false;
    }
    prepare(device, anm);
    ToolState::ReadyToDraw();
    draw();
    flush(anm);
    device->SetTexture(0, nullptr);
    if (Config::THPGuiUpdateFunc)
        Config::THPGuiUpdateFunc();
    else
        overlay();
    device->EndScene();
    live.Restore(device);
    return true;
}

static bool draw9(float t) {
    if (!th9_interpolation_installed)
        return false;
    return snapshot_pass<Live9>(th9_device(), th9_anm_manager(), prepare9, [t] {
        th9_advance_objects(t);
        th9_in_extra_draw = true;
        th9_run_draw_chain((void*)0x004ACFC8);
        th9_in_extra_draw = false;
        th9_undo_objects();
    }, th9_flush_vertex_buffer, th9_draw_thprac_overlay);
}

static bool draw95(float t) {
    // th09.5 repeats the original presentation when the camera owns the scene.
    unsigned char* manager = *(unsigned char**)0x004BDEC8;
    if ((manager && (*(unsigned int*)(manager + 0xFC) & 4)) || !th95_has_interpolated_objects())
        return true;
    auto* device = th95_device();
    if (!device || !th95_anm_manager)
        return false;
    return snapshot_pass<Live95>(device, *th95_anm_manager, prepare95, [t] {
        const bool body = Config::InterpolatePlayerBody != FALSE;
        const bool bullets = Config::InterpolateBulletsAndLasers != FALSE;
        th95_project(t, body, bullets);
        th95_in_extra_draw = true;
        th95_run_draw_chain(th95_chain);
        th95_in_extra_draw = false;
        th95_restore_positions(body, bullets);
    }, th95_flush_vertex_buffer, [device] { th95_draw_thprac_overlay(device); });
}

struct Layout8 {
    TouhouGame game;
    IDirect3DDevice8* (*device)();
    SpritePass sprites;
    bool (*snapshot)(float);
};

static const Layout8* select_layout() {
    static const Layout8 layouts[] = {
        { TouhouGame::Th6, th6_device, { prepare6, th6_project, draw6, th6_restore_positions, true, th6_time_stopped } },
        { TouhouGame::Th7, th7_device, { prepare7, th7_project, draw7, th7_restore_positions, true } },
        { TouhouGame::Th8, th8_device, { prepare8, th8_project, draw8, th8_restore_positions, false } },
        { TouhouGame::Th9, nullptr, {}, draw9 },
        { TouhouGame::Th95, nullptr, {}, draw95 },
    };
    const auto game = detect_game();
    for (const auto& layout : layouts)
        if (layout.game == game)
            return &layout;
    return nullptr;
}
}

bool FullRedraw::Present8(float t) {
    static const auto* layout = select_layout();
    if (!layout)
        return false;
    if (layout->snapshot) {
        if (!layout->snapshot(t))
            return false;
    } else {
        auto* device = layout->device();
        if (!device)
            return false;
        sprites(device, t, layout->sprites);
    }
    d3d8_present_bypassing_hooks();
    return true;
}
