// Touhou 9: Phantasmagoria of Flower View v1.50a

#include <stdio.h>
#include <string.h>
#include "patch_util.h"
#include "limiter.h"
#include "d3d8_hook.h"
#include "tool_state.h"
#include "touhou9.h"
#include "config.h"
#include "player_interpolation.h"
#include "interpolation_diag.h"

using namespace Touhou9;

CEngine* CEngine::Instance = (CEngine*)0x004B3100;
CGame* CGame::Instance = (CGame*)0x004A7D90;

static unsigned int th9_window_update_calls;
static unsigned int th9_diag_draw_calls;
static unsigned int th9_diag_extra_presentations;
static unsigned int th9_diag_last_extras;
static unsigned int th9_d3d_state_failures;
static bool th9_drew_frame;
static bool th9_interpolation_installed;
static bool th9_in_extra_draw;

int __fastcall th9_render_hook(void* chain);
char th9_present_hook();
static bool th9_paused();

int __fastcall th9_window_update_hook(void* self);

// Set by th9_install_bullet_pixel_snapping: 4 when the four frndint were replaced, -1 when a site
// did not match. Only the dump reads it.
static int th9_pixel_snapping_patched;

// ---------------------------------------------------------------------------
// Frame interpolation: the two playfields and both players
// ---------------------------------------------------------------------------
//
// The game has one update chain and one draw chain. 0x42C7E0 walks the draw chain and is
// called from 0x42DD2F; 0x42DB50 presents and is called from 0x42DD6D. The extra presentations
// repeat only the draw chain. Logic, input, timers and the game's own Present wrapper stay in the
// game's frame.
//
// The two sides have independent player and EtamaCtrlInf objects. Their pointers are in the
// per-side table at 0x4A7D94 (player) and 0x4A7D98 (bullets and lasers), with a stride of 0x38.
// Both sides are walked so neither playfield is left at the logic frame rate.

static unsigned char* th9_side_slot(unsigned int player_offset, int side) {
    return *(unsigned char**)(player_offset + (unsigned int)side * 0x38);
}

static unsigned char* th9_player(int side) {
    return th9_side_slot(0x004A7D94, side);
}

static unsigned char* th9_bullet_manager(int side) {
    return th9_side_slot(0x004A7D98, side);
}

static unsigned char* th9_bgscroll(int side) {
    return th9_side_slot(0x004A7D90, side);
}

static void* th9_bgscroll_data(int side) {
    unsigned char* background = th9_bgscroll(side);
    return background != nullptr ? *(void**)(background + 2096) : nullptr;
}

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
    memcpy((void*)th9_engine, state->engine, sizeof(state->engine));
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
    if (anm != nullptr) {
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

struct Th9MotionSample {
    void* object;
    bool body_valid;
    float body_x;
    float body_y;
    float body_dx;
    float body_dy;
    bool option_valid[4];
    float option_x[4];
    float option_y[4];
    float option_dx[4];
    float option_dy[4];
    bool shot_valid[128];
    float shot_x[128];
    float shot_y[128];
    float shot_dx[128];
    float shot_dy[128];
};

static Th9MotionSample th9_motion[2];

static float th9_motion_delta(float current, float previous) {
    const float delta = current - previous;
    if (delta > 64.0f || delta < -64.0f)
        return 0.0f;
    return delta;
}

static __int16 th9_poll_input(int side) {
    return get_input(side);
}

static bool th9_replay_input(int side, unsigned int* input) {
    if (CGame::Instance->replay == nullptr || !CGame::Instance->replay->is_replay)
        return false;
    const unsigned char* manager = *(unsigned char* const*)0x004A7E64;
    if (manager != nullptr && *(const int*)(manager + 0x114) == 1) {
        const unsigned short* next =
            *(const unsigned short* const*)(manager + 0x0C + side * 4);
        if (next != nullptr) {
            *input = *next;
            return true;
        }
    }
    *input = *(const unsigned short*)(0x004ACE18 + 0x8E * side);
    return true;
}

static PlayerInterpolation::Step th9_predicted_player_step(int side) {
    PlayerInterpolation::Step step = { 0.0f, 0.0f };
    if ((*(unsigned int*)0x004A7EC4 & 4) == 0)
        return step;
    unsigned char* player = th9_player(side);
    if (player == nullptr || *(unsigned int*)(player + 0xA8) == 0)
        return step;

    unsigned int input;
    if (CGame::Instance->replay != nullptr && CGame::Instance->replay->is_replay) {
        if (!th9_replay_input(side, &input))
            return step;
    } else {
        unsigned char* input_state = (unsigned char*)(0x004ACE18 + 0x8E * side);
        input = PlayerInterpolation::PollWithoutState<0x2C>(
            th9_poll_input, side, input_state);
    }
    const PlayerInterpolation::Controls controls =
        PlayerInterpolation::StandardControls(input, InputState::Focus);

    unsigned char* speed = *(unsigned char**)(player + 197432);
    if (speed == nullptr)
        return step;
    step = PlayerInterpolation::FromSpeeds(controls.direction, controls.focus,
        *(float*)(speed + 20), *(float*)(speed + 24),
        *(float*)(speed + 28), *(float*)(speed + 32));
    step.x *= *(float*)(player + 7396) * *(float*)(player + 7388) * *(float*)0x004B36B8;
    step.y *= *(float*)(player + 7400) * *(float*)(player + 7392) * *(float*)0x004B36B8;

    const float x = *(float*)(player + 0x1B88);
    const float y = *(float*)(player + 0x1B8C);
    PlayerInterpolation::ClampStep(x, y, *(float*)0x004A80F0,
        *(float*)0x004A80F0 + *(float*)0x004A80F8,
        *(float*)0x004A80F4, *(float*)0x004A80F4 + *(float*)0x004A80FC,
        &step);
    return step;
}

static void th9_measure_players() {
    for (int side = 0; side < 2; side++) {
        unsigned char* player = th9_player(side);
        Th9MotionSample& motion = th9_motion[side];
        if (player == nullptr) {
            memset(&motion, 0, sizeof(motion));
            continue;
        }
        if (motion.object != player) {
            memset(&motion, 0, sizeof(motion));
            motion.object = player;
        }

        const float body_x = *(float*)(player + 0x1B88);
        const float body_y = *(float*)(player + 0x1B8C);
        float measured_dx = 0.0f;
        float measured_dy = 0.0f;
        if (motion.body_valid) {
            measured_dx = th9_motion_delta(body_x, motion.body_x);
            measured_dy = th9_motion_delta(body_y, motion.body_y);
        }
        const PlayerInterpolation::Step predicted = th9_predicted_player_step(side);
        motion.body_dx = predicted.x != 0.0f || predicted.y != 0.0f
                             ? predicted.x
                             : measured_dx;
        motion.body_dy = predicted.x != 0.0f || predicted.y != 0.0f
                             ? predicted.y
                             : measured_dy;
        motion.body_valid = true;
        motion.body_x = body_x;
        motion.body_y = body_y;

        for (int i = 0; i < 4; i++) {
            unsigned char* option = player + 197720 + i * 708;
            const float x = *(float*)(option);
            const float y = *(float*)(option + 4);
            if (*(unsigned int*)(option + 24) == 0) {
                motion.option_valid[i] = false;
                motion.option_dx[i] = 0.0f;
                motion.option_dy[i] = 0.0f;
            } else if (motion.option_valid[i]) {
                motion.option_dx[i] = th9_motion_delta(x, motion.option_x[i]);
                motion.option_dy[i] = th9_motion_delta(y, motion.option_y[i]);
            } else {
                motion.option_valid[i] = true;
                motion.option_dx[i] = 0.0f;
                motion.option_dy[i] = 0.0f;
            }
            motion.option_x[i] = x;
            motion.option_y[i] = y;
        }

        for (int i = 0; i < 128; i++) {
            unsigned char* shot = player + 49436 + i * 1156;
            const float x = *(float*)(shot + 676);
            const float y = *(float*)(shot + 680);
            if (*(unsigned short*)(shot + 1122) != 1) {
                motion.shot_valid[i] = false;
                motion.shot_dx[i] = 0.0f;
                motion.shot_dy[i] = 0.0f;
            } else if (motion.shot_valid[i]) {
                motion.shot_dx[i] = th9_motion_delta(x, motion.shot_x[i]);
                motion.shot_dy[i] = th9_motion_delta(y, motion.shot_y[i]);
            } else {
                motion.shot_valid[i] = true;
                motion.shot_dx[i] = 0.0f;
                motion.shot_dy[i] = 0.0f;
            }
            motion.shot_x[i] = x;
            motion.shot_y[i] = y;
        }
    }
}

struct Th9PlayerSaved {
    float body[2];
    float options[4][2];
    float shots[128][2];
};

static Th9PlayerSaved th9_player_saved[2];

static void th9_advance_players(float t) {
    const bool body = Config::InterpolatePlayerBody != FALSE;
    const bool shots = Config::InterpolatePlayerShots != FALSE;
    for (int side = 0; side < 2; side++) {
        unsigned char* player = th9_player(side);
        if (player == nullptr)
            continue;
        Th9PlayerSaved& saved = th9_player_saved[side];
        Th9MotionSample& motion = th9_motion[side];

        float* body_position = (float*)(player + 0x1B88);
        saved.body[0] = body_position[0];
        saved.body[1] = body_position[1];
        if (body) {
            body_position[0] += motion.body_dx * t;
            body_position[1] += motion.body_dy * t;
        }

        for (int i = 0; i < 4; i++) {
            float* option = (float*)(player + 197720 + i * 708);
            saved.options[i][0] = option[0];
            saved.options[i][1] = option[1];
            if (body && motion.option_valid[i]) {
                option[0] += motion.option_dx[i] * t;
                option[1] += motion.option_dy[i] * t;
            }
        }

        for (int i = 0; i < 128; i++) {
            float* shot = (float*)(player + 49436 + i * 1156 + 676);
            saved.shots[i][0] = shot[0];
            saved.shots[i][1] = shot[1];
            if (shots && motion.shot_valid[i]) {
                shot[0] += motion.shot_dx[i] * t;
                shot[1] += motion.shot_dy[i] * t;
            }
        }
    }
}

static void th9_undo_players() {
    for (int side = 0; side < 2; side++) {
        unsigned char* player = th9_player(side);
        if (player == nullptr)
            continue;
        Th9PlayerSaved& saved = th9_player_saved[side];

        float* body_position = (float*)(player + 0x1B88);
        body_position[0] = saved.body[0];
        body_position[1] = saved.body[1];
        for (int i = 0; i < 4; i++) {
            float* option = (float*)(player + 197720 + i * 708);
            option[0] = saved.options[i][0];
            option[1] = saved.options[i][1];
        }
        for (int i = 0; i < 128; i++) {
            float* shot = (float*)(player + 49436 + i * 1156 + 676);
            shot[0] = saved.shots[i][0];
            shot[1] = saved.shots[i][1];
        }
    }
}

static const unsigned int th9_bullet_array = 0x1A900;
static const unsigned int th9_bullet_stride = 0x10C4;
static const unsigned int th9_bullet_state = 0xDBE;
static const unsigned int th9_bullet_position = 0xD4C;
static const unsigned int th9_bullet_velocity = 0xD58;
static const unsigned int th9_bullet_slots = 536;

static float th9_bullet_saved[2][th9_bullet_slots][3];
static unsigned int th9_bullets_projected;

static void th9_advance_bullets(float t) {
    th9_bullets_projected = 0;
    for (int side = 0; side < 2; side++) {
        unsigned char* manager = th9_bullet_manager(side);
        if (manager == nullptr)
            continue;
        for (unsigned int i = 0; i < th9_bullet_slots; i++) {
            unsigned char* bullet = manager + th9_bullet_array + i * th9_bullet_stride;
            float* position = (float*)(bullet + th9_bullet_position);
            float* velocity = (float*)(bullet + th9_bullet_velocity);
            th9_bullet_saved[side][i][0] = position[0];
            th9_bullet_saved[side][i][1] = position[1];
            th9_bullet_saved[side][i][2] = position[2];
            const unsigned short state = *(unsigned short*)(bullet + th9_bullet_state);
            if (state == 0 || state == 6)
                continue;
            // 2..4 are the spawn animations and 5 is the cancel animation. They move by the
            // same fractions the game uses for those states.
            float fraction = 1.0f;
            if (state == 2 || state == 5)
                fraction = 0.5f;
            else if (state == 3)
                fraction = 0.4f;
            else if (state == 4)
                fraction = 1.0f / 3.0f;
            position[0] += velocity[0] * fraction * t;
            position[1] += velocity[1] * fraction * t;
            position[2] += velocity[2] * fraction * t;
            ++th9_bullets_projected;
        }
    }
}

static void th9_undo_bullets() {
    for (int side = 0; side < 2; side++) {
        unsigned char* manager = th9_bullet_manager(side);
        if (manager == nullptr)
            continue;
        for (unsigned int i = 0; i < th9_bullet_slots; i++) {
            unsigned char* bullet = manager + th9_bullet_array + i * th9_bullet_stride;
            float* position = (float*)(bullet + th9_bullet_position);
            position[0] = th9_bullet_saved[side][i][0];
            position[1] = th9_bullet_saved[side][i][1];
            position[2] = th9_bullet_saved[side][i][2];
        }
    }
}

static const unsigned int th9_laser_array = 0x24D424;
static const unsigned int th9_laser_stride = 0x59C;
static const unsigned int th9_laser_start = 0x558;
static const unsigned int th9_laser_end = 0x55C;
static const unsigned int th9_laser_length = 0x560;
static const unsigned int th9_laser_speed = 0x56C;
static const unsigned int th9_laser_active = 0x584;
static const unsigned int th9_laser_slots = 48;

static float th9_laser_saved_start[2][th9_laser_slots];
static float th9_laser_saved_end[2][th9_laser_slots];
static unsigned int th9_lasers_projected;

static void th9_advance_lasers(float t) {
    th9_lasers_projected = 0;
    const float rate = *(float*)0x004B36B8;
    for (int side = 0; side < 2; side++) {
        unsigned char* manager = th9_bullet_manager(side);
        if (manager == nullptr)
            continue;
        for (unsigned int i = 0; i < th9_laser_slots; i++) {
            unsigned char* laser = manager + th9_laser_array + i * th9_laser_stride;
            float* start = (float*)(laser + th9_laser_start);
            float* end = (float*)(laser + th9_laser_end);
            th9_laser_saved_start[side][i] = *start;
            th9_laser_saved_end[side][i] = *end;
            if (*(unsigned int*)(laser + th9_laser_active) == 0)
                continue;
            const float length = *(float*)(laser + th9_laser_length);
            const float speed = *(float*)(laser + th9_laser_speed);
            const float projected_end = *end + rate * speed * t;
            float projected_start = *start;
            if (projected_end - projected_start > length)
                projected_start = projected_end - length;
            if (projected_start < 0.0f)
                projected_start = 0.0f;
            *end = projected_end;
            *start = projected_start;
            ++th9_lasers_projected;
        }
    }
}

static void th9_undo_lasers() {
    for (int side = 0; side < 2; side++) {
        unsigned char* manager = th9_bullet_manager(side);
        if (manager == nullptr)
            continue;
        for (unsigned int i = 0; i < th9_laser_slots; i++) {
            unsigned char* laser = manager + th9_laser_array + i * th9_laser_stride;
            *(float*)(laser + th9_laser_start) = th9_laser_saved_start[side][i];
            *(float*)(laser + th9_laser_end) = th9_laser_saved_end[side][i];
        }
    }
}

static void th9_advance_objects(float t) {
    if (Config::InterpolatePlayerBody != FALSE || Config::InterpolatePlayerShots != FALSE)
        th9_advance_players(t);
    if (Config::InterpolateBulletsAndLasers != FALSE) {
        th9_advance_bullets(t);
        th9_advance_lasers(t);
    }
    unsigned int body = 0;
    unsigned int options = 0;
    unsigned int shots = 0;
    for (int side = 0; side < 2; ++side) {
        if (th9_motion[side].body_valid)
            ++body;
        for (unsigned int i = 0; i < 4; ++i)
            if (th9_motion[side].option_valid[i])
                ++options;
        for (unsigned int i = 0; i < 128; ++i)
            if (th9_motion[side].shot_valid[i])
                ++shots;
    }
    const bool gameplay = (*(unsigned int*)0x004A7EC4 & 4) != 0 && !th9_paused();
    InterpolationDiag::Report(
        gameplay && Config::InterpolatePlayerBody ? body : 0u,
        gameplay && Config::InterpolatePlayerBody ? options : 0u,
        gameplay && Config::InterpolatePlayerShots ? shots : 0u,
        gameplay && Config::InterpolateBulletsAndLasers ? th9_bullets_projected : 0u,
        gameplay && Config::InterpolateBulletsAndLasers ? th9_lasers_projected : 0u);
}

static void th9_undo_objects() {
    if (Config::InterpolatePlayerBody != FALSE || Config::InterpolatePlayerShots != FALSE)
        th9_undo_players();
    if (Config::InterpolateBulletsAndLasers != FALSE) {
        th9_undo_bullets();
        th9_undo_lasers();
    }
}

static auto th9_run_draw_chain = (int(__thiscall*)(void*))0x0042C7E0;
static auto th9_reset_vertex_buffer = (void(__thiscall*)(void*))0x00439680;
static auto th9_flush_vertex_buffer = (int(__thiscall*)(void*))0x004396A0;
static auto th9_reset_render_state = (int(__thiscall*)(void*))0x0042FF00;
static auto th9_select_view = (int(__thiscall*)(void*, int))0x00403D90;
static auto th9_game_present = (char(__cdecl*)())0x0042DB50;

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

static unsigned int th9_fps_next_update;

static bool th9_fps_measurement_due() {
    // Extra draws already hold the measurement window; they must still reach the
    // FPS text path, but must not consume the next game-frame measurement.
    if (th9_in_extra_draw)
        return false;

    const unsigned int now = timeGetTime();
    if (th9_fps_next_update != 0 && now - th9_fps_next_update < 500)
        return false;
    th9_fps_next_update = now + 500;
    return true;
}

static float th9_measured_fps() {
    *(unsigned int*)0x004B42CC = 0;
    return Limiter::MeasuredFps();
}

// 0x4316C2 starts the game's 500ms frame-rate window. vpatch replaces that
// instruction and enters its own timing stub; this does the same with the rate
// the limiter measured. The false branch still reaches 0x4318E5, which draws
// the FPS text from the live buffer.
static __declspec(naked) void th9_fps_hook() {
    __asm {
        call th9_fps_measurement_due
        test al, al
        jz skip
        call th9_measured_fps
        sub esp, 8
        fst dword ptr [ebp - 4]
        mov eax, 00431805h
        jmp eax
    skip:
        mov eax, 004318E5h
        jmp eax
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

static bool th9_draw_state_is_current() {
    for (int side = 0; side < 2; side++) {
        unsigned char* background = th9_bgscroll(side);
        if (background != th9_draw_state.bgscroll_object[side])
            return false;
        if (th9_player(side) != th9_draw_state.player_object[side] ||
            th9_bullet_manager(side) != th9_draw_state.bullet_object[side])
            return false;
        if (background == nullptr ||
            th9_bgscroll_data(side) != th9_draw_state.bgscroll_data[side])
            return false;
    }
    return true;
}

static bool th9_extra_draw_pass(float t) {
    IDirect3DDevice8* device = th9_device();
    unsigned char* anm = th9_anm_manager();
    if (device == nullptr || anm == nullptr)
        return false;

    // A stage change can replace the background object between the game's draw and this
    // presentation. Never restore an older scene into the new object.
    if (!th9_draw_state_is_current())
        th9_snapshot_save(&th9_draw_state);

    // The game's own pass has already ended. Start the repeat from the state captured immediately
    // before its draw chain, then put the live state back afterwards.
    th9_snapshot_save(&th9_live_state);
    th9_snapshot_restore(&th9_draw_state);
    th9_fps_state_restore(&th9_live_state.fps);
    th9_fps_window_hold();

    Th9D3DState d3d_state;
    th9_d3d_state_save(device, &d3d_state);

    device->BeginScene();
    th9_reset_vertex_buffer(anm);
    *(unsigned int*)0x004B3894 = 0xFF;
    th9_select_view((void*)th9_engine, 2);
    th9_reset_render_state((void*)th9_engine);
    ToolState::ReadyToDraw();

    th9_advance_objects(t);
    th9_in_extra_draw = true;
    th9_run_draw_chain((void*)0x004ACFC8);
    th9_in_extra_draw = false;
    th9_undo_objects();

    th9_flush_vertex_buffer(anm);
    device->SetTexture(0, nullptr);
    if (Config::THPGuiUpdateFunc != nullptr)
        Config::THPGuiUpdateFunc();
    else
        th9_draw_thprac_overlay();
    device->EndScene();

    th9_d3d_state_restore(device, &d3d_state);
    th9_snapshot_restore(&th9_live_state);
    return true;
}

static void th9_extra_presentation(float t) {
    if (th9_interpolation_installed)
        th9_extra_draw_pass(t);
    d3d8_present_bypassing_hooks();
}

// ---------------------------------------------------------------------------
// Bullet pixel snapping
// ---------------------------------------------------------------------------
//
// sub_43A0F0 draws a sprite's four quad vertices and rounds them to whole pixels when bit 0 of the
// flags argument is set: 0x43A106 tests that bit, 0x43A178 is the branch, and the four frndint at
// 0x43A180, 0x43A18E, 0x43A19C and 0x43A1AA each feed an fsub 0.5 (flt_490F54) that turns the
// rounded value into a pixel boundary. This is the game's no-rotation draw, so it is where every
// bullet's position gets quantised. The four frndint become NOPs and the fsub 0.5 stays, turning
// round(v) - 0.5 into v - 0.5.
//
// Dropping the rounding is only half of it here. The atlas is A4R4G4B4 - 16 alpha levels - and the
// sprites sit edge to edge (etama.png: 168 sprites, 13.8% of the edge texels partially transparent,
// the same numbers th07 and th08 report), so a sprite drawn at a fractional position samples past
// its own rectangle and picks up its neighbour. That is the streaking.

// ---------------------------------------------------------------------------
// One texture per sprite
// ---------------------------------------------------------------------------
//
// th06's answer, which is the one that fits this game: give the sprite a texture of its own, run
// the UV over the whole of it, and set the address mode to CLAMP so a sample that strays past 0 or
// 1 is pinned to the sprite's own edge instead of reaching the neighbour. Nothing is squeezed and
// the pixels are copied unchanged.
//
// It has to be this and not th07/th08's premultiplied copy, because this game does not blend with
// SRCALPHA: sub_43A030 picks the source blend from vm+0x1F8 bits 4-5 and sets either ONE or
// INVSRCALPHA. Premultiplying the copy and switching the blend to ONE - which is what makes the
// th07/th08 copies exact - would change what those two blends produce.
//
// Only sprites up to 32 pixels get a texture: the bullet atlases hold nothing larger, and leaving
// the big sheets on the atlas keeps the texture count down.

static const unsigned int th9_vm_sprite = 0x224;
static const unsigned int th9_sprite_size = 0x38;
static const unsigned int th9_copy_max = 256;
static const int th9_copy_max_pixels = 32;

struct Th9SpriteCopy {
    unsigned char* original;
    unsigned char* copy;
    IDirect3DTexture8* atlas;
};

static Th9SpriteCopy th9_copies[th9_copy_max];
static unsigned int th9_copy_count;
static int th9_copy_failure;    // why the last creation gave up, for the diagnostics
static bool th9_copies_enabled; // set once the patch installed
static int th9_current_is_copy; // the sprite this draw uses came from a copy

static unsigned char* th9_build_copy(unsigned char* sprite) {
    IDirect3DTexture8* atlas = *(IDirect3DTexture8**)(sprite + 0x04);
    if (atlas == nullptr) {
        th9_copy_failure = 2;
        return nullptr;
    }

    D3DSURFACE_DESC description;
    if (atlas->GetLevelDesc(0, &description) != D3D_OK) {
        th9_copy_failure = 10;
        return nullptr;
    }

    // The sprite stores UV rather than pixels - LoadSprite divided the pixel rectangle by the atlas
    // size - so this is that division undone
    const float atlas_width = (float)description.Width;
    const float atlas_height = (float)description.Height;
    const int left = (int)(*(float*)(sprite + 0x20) * atlas_width + 0.5f);
    const int top = (int)(*(float*)(sprite + 0x24) * atlas_height + 0.5f);
    const int width = (int)((*(float*)(sprite + 0x28) - *(float*)(sprite + 0x20)) * atlas_width + 0.5f);
    const int height = (int)((*(float*)(sprite + 0x2C) - *(float*)(sprite + 0x24)) * atlas_height + 0.5f);
    if (width <= 0 || height <= 0 || width > th9_copy_max_pixels || height > th9_copy_max_pixels) {
        th9_copy_failure = 3;
        return nullptr;
    }

    unsigned int bpp;
    switch (description.Format) {
    case D3DFMT_A8R8G8B8:
    case D3DFMT_X8R8G8B8:
        bpp = 4;
        break;
    case D3DFMT_A4R4G4B4:
    case D3DFMT_A1R5G5B5:
    case D3DFMT_R5G6B5:
        bpp = 2;
        break;
    default:
        th9_copy_failure = 4;
        return nullptr;
    }

    IDirect3DDevice8* device = CEngine::Instance->d3d8_device;
    if (device == nullptr) {
        th9_copy_failure = 11;
        return nullptr;
    }

    IDirect3DTexture8* texture = nullptr;
    if (device->CreateTexture(width, height, 1, 0, description.Format, D3DPOOL_MANAGED, &texture) != D3D_OK) {
        th9_copy_failure = 12;
        return nullptr;
    }

    D3DLOCKED_RECT source_rect;
    if (atlas->LockRect(0, &source_rect, nullptr, D3DLOCK_READONLY) != D3D_OK) {
        texture->Release();
        th9_copy_failure = 13;
        return nullptr;
    }
    D3DLOCKED_RECT target_rect;
    if (texture->LockRect(0, &target_rect, nullptr, 0) != D3D_OK) {
        atlas->UnlockRect(0);
        texture->Release();
        th9_copy_failure = 5;
        return nullptr;
    }

    for (int y = 0; y < height; y++) {
        const int sy = top + y;
        if (sy < 0 || sy >= (int)description.Height)
            continue;
        const unsigned char* source_row = (const unsigned char*)source_rect.pBits + sy * source_rect.Pitch;
        unsigned char* target_row = (unsigned char*)target_rect.pBits + y * target_rect.Pitch;
        for (int x = 0; x < width; x++) {
            const int sx = left + x;
            if (sx < 0 || sx >= (int)description.Width)
                continue;
            memcpy(target_row + x * bpp, source_row + sx * bpp, bpp);
        }
    }

    atlas->UnlockRect(0);
    texture->UnlockRect(0);

    unsigned char* copy = (unsigned char*)malloc(th9_sprite_size);
    if (copy == nullptr) {
        texture->Release();
        th9_copy_failure = 8;
        return nullptr;
    }
    memcpy(copy, sprite, th9_sprite_size);
    // The UV covers the copy edge to edge: a whole position lands the samples on texel centres, a
    // fractional one mixes inside this sprite only, because CLAMP pins whatever strays past 0 and 1
    *(IDirect3DTexture8**)(copy + 0x04) = texture;
    *(float*)(copy + 0x20) = 0.0f;
    *(float*)(copy + 0x24) = 0.0f;
    *(float*)(copy + 0x28) = 1.0f;
    *(float*)(copy + 0x2C) = 1.0f;

    th9_copies[th9_copy_count].original = sprite;
    th9_copies[th9_copy_count].copy = copy;
    th9_copies[th9_copy_count].atlas = atlas;
    th9_copy_count++;
    return copy;
}

static unsigned char* th9_copy_for(unsigned char* sprite) {
    if (!th9_copies_enabled)
        return nullptr;
    for (unsigned int i = 0; i < th9_copy_count; i++) {
        // The sprite the vm carries after the first replacement is the copy itself
        if (th9_copies[i].copy == sprite)
            return sprite;
        if (th9_copies[i].original == sprite) {
            // A stage change frees and reloads the sprite arrays, and a reloaded one can land on an
            // address an older copy was taken from. The texture is what says whether it is still the
            // same sprite
            if (th9_copies[i].atlas == *(IDirect3DTexture8**)(sprite + 0x04))
                return th9_copies[i].copy;
            memset(&th9_copies[i], 0, sizeof(th9_copies[i]));
            break;
        }
    }
    if (th9_copy_count >= th9_copy_max) {
        th9_copy_failure = 9;
        return nullptr;
    }
    return th9_build_copy(sprite);
}

static void th9_bind(unsigned char* vm) {
    th9_current_is_copy = 0;
    if (vm == nullptr)
        return;
    unsigned char* sprite = *(unsigned char**)(vm + th9_vm_sprite);
    if (sprite == nullptr)
        return;
    unsigned char* copy = th9_copy_for(sprite);
    if (copy == nullptr)
        return;
    *(unsigned char**)(vm + th9_vm_sprite) = copy;
    th9_current_is_copy = 1;
}

// The address mode is per-stage rather than per-texture in D3D8, so it goes back to WRAP for
// everything that still draws from an atlas
static void th9_set_address_mode() {
    IDirect3DDevice8* device = CEngine::Instance->d3d8_device;
    if (device == nullptr)
        return;
    const DWORD mode = th9_current_is_copy ? D3DTADDRESS_CLAMP : D3DTADDRESS_WRAP;
    device->SetTextureStageState(0, D3DTSS_ADDRESSU, mode);
    device->SetTextureStageState(0, D3DTSS_ADDRESSV, mode);
}

// 0x43A0F0 is `push ebp; mov ebp, esp; sub esp, 0Ch` (6 bytes), replaced by a 5-byte jump and a
// NOP. The hook replays those three instructions and resumes at 0x43A0F6.
static __declspec(naked) void th9_draw_hook() {
    __asm {
        pushad
        mov eax, [esp + 32 + 4]   // arg1, the AnmVm
        push eax
        call th9_bind
        add esp, 4
        popad
        push ebp
        mov ebp, esp
        sub esp, 0Ch
        mov eax, 0043A0F6h
        jmp eax
    }
}

// 0x43A504 is `push offset flt_4DC558` (5 bytes), the step between setting the blend and submitting
// the quad, so the address mode is right for the draw that follows
static __declspec(naked) void th9_address_hook() {
    __asm {
        pushad
        call th9_set_address_mode
        popad
        push 4DC558h
        mov eax, 0043A509h
        jmp eax
    }
}

static void th9_install_bullet_pixel_snapping() {
    static const unsigned int rounding[] = { 0x0043A180, 0x0043A18E, 0x0043A19C, 0x0043A1AA };
    static const BYTE prologue[] = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x0C };
    static const BYTE push_site[] = { 0x68, 0x58, 0xC5, 0x4D, 0x00 };
    th9_pixel_snapping_patched = -1;
    for (unsigned int i = 0; i < 4; i++) {
        if (*(BYTE*)rounding[i] != 0xD9 || *(BYTE*)(rounding[i] + 1) != 0xFC) {
            printf("th09 sprite rounding at 0x%08X doesn't look like a known one, skipping!\n", rounding[i]);
            return;
        }
    }
    for (unsigned int i = 0; i < 6; i++) {
        if (*(BYTE*)(0x0043A0F0 + i) != prologue[i]) {
            printf("th09 draw entry doesn't look like a known one, skipping!\n");
            return;
        }
    }
    for (unsigned int i = 0; i < 5; i++) {
        if (*(BYTE*)(0x0043A504 + i) != push_site[i]) {
            printf("th09 blend site doesn't look like a known one, skipping!\n");
            return;
        }
    }
    if (CEngine::Instance->d3d8_device == nullptr) {
        printf("th09 has no D3D8 device yet, sprites keep the atlas\n");
        return;
    }

    for (unsigned int i = 0; i < 4; i++) {
        BYTE nop[2] = { 0x90, 0x90 };
        patch_bytes(rounding[i], nop, sizeof(nop));
    }
    patch_jmp(0x0043A0F0, th9_draw_hook);
    BYTE nop[] = { 0x90 };
    patch_bytes(0x0043A0F5, nop, sizeof(nop));
    patch_jmp(0x0043A504, th9_address_hook);

    th9_copies_enabled = true;
    th9_pixel_snapping_patched = 4;
    printf("th09 sprites drawn at their fractional position (rounding dropped, one texture per sprite)\n");
}

int __fastcall th9_render_hook(void* chain) {
    if (th9_resolve_thprac())
        th9_thprac_frame_ready = *th9_thprac_progress == 2;
    if (!th9_drew_frame)
        th9_snapshot_save(&th9_draw_state);
    const int result = th9_run_draw_chain(chain);
    ++th9_diag_draw_calls;
    th9_drew_frame = true;
    return result;
}

char th9_present_hook() {
    if ((*(unsigned int*)0x004A7EC4 & 4) != 0 && !th9_paused() &&
        th9_bgscroll_data(0) != nullptr && th9_bgscroll_data(1) != nullptr)
        th9_measure_players();

    LARGE_INTEGER base;
    QueryPerformanceCounter(&base);
    const char result = th9_game_present();

    Limiter::MarkFrameWorkEnd();
    ToolState::WatchFrameDrawn();

    if (th9_drew_frame && Limiter::InterpolationAllowed()) {
        const double rate = Limiter::PresentRate();
        LARGE_INTEGER spacing;
        const unsigned int extras = Limiter::ExtraPresentations(rate, spacing);
        unsigned int dropped = 0;

        LARGE_INTEGER frame_start = Limiter::FrameStart();
        LARGE_INTEGER frame_wait = Limiter::FrameWait();
        LARGE_INTEGER game_work;
        game_work.QuadPart = base.QuadPart - frame_start.QuadPart;
        const bool has_deadline = frame_start.QuadPart > 0 && game_work.QuadPart > 0;
        LARGE_INTEGER deadline;
        deadline.QuadPart = frame_start.QuadPart + frame_wait.QuadPart;

        for (unsigned int k = 1; k <= extras && spacing.QuadPart > 0; ++k) {
            LARGE_INTEGER target;
            target.QuadPart = base.QuadPart + spacing.QuadPart * (LONGLONG)k;
            if (has_deadline && target.QuadPart + game_work.QuadPart > deadline.QuadPart) {
                ++dropped;
                continue;
            }
            Limiter::WaitUntil(target);
            th9_extra_presentation((float)k / (float)(extras + 1));
            ++th9_diag_extra_presentations;
        }
        th9_diag_last_extras = extras;
        Limiter::NoteInterpolationExtras(extras, dropped);
    }

    th9_drew_frame = false;
    return result;
}

static void th9_install_interpolation() {
    bool drew = false;
    bool presented = false;
    {
        BYTE* site = (BYTE*)0x0042DD2F;
        if (site[0] == 0xE8 &&
            *(DWORD*)(site + 1) == 0x0042C7E0 - (0x0042DD2F + 5)) {
            patch_call(0x0042DD2F, th9_render_hook);
            drew = true;
        } else {
            printf("th09 draw chain call at 0x42DD2F doesn't look like a known one, skipping!\n");
        }
    }
    {
        BYTE* site = (BYTE*)0x0042DD6D;
        if (site[0] == 0xE8 &&
            *(DWORD*)(site + 1) == 0x0042DB50 - (0x0042DD6D + 5)) {
            patch_call(0x0042DD6D, th9_present_hook);
            presented = true;
        } else {
            printf("th09 present call at 0x42DD6D doesn't look like a known one, skipping!\n");
        }
    }
    th9_interpolation_installed = drew && presented;
    if (th9_interpolation_installed) {
        printf("Frame interpolation: th09 both playfields installed (setting %d)\n",
            Config::Interpolation);
    }
}

static void th9_install_fps_measurement() {
    BYTE* site = (BYTE*)0x004316C2;
    if (site[0] == 0x8B && site[1] == 0x0D &&
        *(DWORD*)(site + 2) == 0x004B42CC) {
        patch_jmp(0x004316C2, th9_fps_hook);
        BYTE nop = 0x90;
        patch_bytes(0x004316C7, &nop, sizeof(nop));
    } else {
        printf("th09 fps measurement at 0x4316C2 doesn't look like a known one, skipping!\n");
    }
}

void th9_install_patches() {
    {
        // Leave the loop as soon as the frame is due: the game's own wait loop runs at
        // 0x42DC74..0x42DC8D, and 0x42DC72 is the 2-byte jnz that enters it. Only the opcode is
        // rewritten (75 -> EB), so the displacement 19h stays and the jump lands on the loop's
        // exit at 0x42DC8D instead of its body.
        BYTE patch[] = { 0xEB };
        patch_bytes(0x0042DC72, patch, sizeof(patch));
    }
    {
        // Don't sleep in the main loop: 0x42DC64 is the 6-byte near jnz that branches to the
        // Sleep path at 0x42DD77 when the frame is not due yet. NOPing it keeps the loop running
        // instead of yielding the rest of the timeslice.
        BYTE patch[] = { 0x90, 0x90, 0x90, 0x90, 0x90, 0x90 };
        patch_bytes(0x0042DC64, patch, sizeof(patch));
    }
    {
        // Hook window update: 0x42E6A6 is `call sub_42DC40` (CWindowManager__Update), with the
        // window manager in ecx (offset hWnd, 0x4B30B0) - the same shape the hook takes.
        patch_call(0x0042E6A6, th9_window_update_hook);
    }
    if (Config::CalcFPS)
        th9_install_fps_measurement();
    // Always install: the in-game switch can enable interpolation without a restart.
    th9_install_interpolation();
}

void th9_diag_dump() {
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
    fprintf(file, "window update calls: %u\n", th9_window_update_calls);
    fprintf(file, "D3D8 device: %s\n",
        CEngine::Instance->d3d8_device != nullptr ? "created" : "not yet");
    fprintf(file, "logic frame rate: %.2f, configured presentation rate: %.2f\n",
        Limiter::game_fps, Limiter::PresentRate());
    // Whether the rounding was dropped: 90 90 means the draw really runs at the fractional
    // position. 0 means the install never ran, -1 means a site did not match.
    fprintf(file, "pixel snapping: %d of 4 frndint replaced, 0x0043A180 now holds %02X %02X\n",
        th9_pixel_snapping_patched,
        *(unsigned char*)0x0043A180, *(unsigned char*)0x0043A181);
    // One texture per sprite: how many were made, and the last reason one was refused. 0 is "no
    // failure so far"; 3 means the sprite was larger than the 32-pixel cap, 9 means the table filled.
    fprintf(file, "sprite copies: %u made, last failure %d\n", th9_copy_count, th9_copy_failure);
    fprintf(file, "frame interpolation: %s, draw calls %u, extra presentations %u, last frame asked %u\n",
        th9_interpolation_installed ? "installed" : "not installed",
        th9_diag_draw_calls, th9_diag_extra_presentations, th9_diag_last_extras);
    fprintf(file, "extra D3D state blocks: %u failed to capture\n", th9_d3d_state_failures);
    for (int side = 0; side < 2; ++side) {
        unsigned char* player = th9_player(side);
        unsigned char* manager = th9_bullet_manager(side);
        unsigned int bullets = 0;
        unsigned int lasers = 0;
        if (manager != nullptr) {
            for (unsigned int i = 0; i < th9_bullet_slots; ++i) {
                unsigned char* bullet = manager + th9_bullet_array + i * th9_bullet_stride;
                const unsigned short state = *(unsigned short*)(bullet + th9_bullet_state);
                if (state != 0 && state != 6)
                    ++bullets;
            }
            for (unsigned int i = 0; i < th9_laser_slots; ++i) {
                unsigned char* laser = manager + th9_laser_array + i * th9_laser_stride;
                if (*(unsigned int*)(laser + th9_laser_active) != 0)
                    ++lasers;
            }
        }
        fprintf(file, "side %d: player %p", side, player);
        if (player != nullptr) {
            fprintf(file, " (%.2f, %.2f)", *(float*)(player + 0x1B88),
                *(float*)(player + 0x1B8C));
        }
        fprintf(file, ", bullets %u, lasers %u\n", bullets, lasers);
    }

    fclose(file);
    printf("Wrote oilp_diag.txt\n");
}

int __fastcall th9_window_update_hook(void* self) {
    // The D3D8 Present hook has to be installed from here rather than during process
    // initialisation: doing it early leaves the D3D8 titles stuck before their main loop (the same
    // reason th95 waits for its first window update). Install does nothing until a device exists
    // and only hooks once, so calling it every frame is what the interface expects.
    IDirect3DDevice8* device = CEngine::Instance->d3d8_device;
    if (device != nullptr) {
        D3D8Hook::Install(device);
        // The per-sprite textures need the device that was just created, so the snapping goes in
        // here rather than in th9_install_patches
        static bool snapping_attempted = false;
        if (!snapping_attempted) {
            snapping_attempted = true;
            if (Config::FixBulletPixelSnapping)
                th9_install_bullet_pixel_snapping();
        }
    }

    ++th9_window_update_calls;
    Limiter::Tick();
    return CWindowManager__Update(self);
}

// sub_41AA5F sets CGame+0x13C when its Pause key is pressed, and its update returns early
// while any of +0x13C..+0x13E is nonzero.
static bool th9_paused() {
    const unsigned char* game = (const unsigned char*)CGame::Instance;
    return game[0x13C] != 0 || game[0x13D] != 0 || game[0x13E] != 0;
}

FPSTarget th9_replay_callback() {
    if (CGame::Instance->replay && CGame::Instance->replay->is_replay) {
        if (th9_paused())
            return FPSTarget::Game;
        const auto input = *(unsigned short*)0x004ACF34;
        if (input & InputState::Focus)
            return FPSTarget::ReplaySlow;
        else if (input & (InputState::Skip | InputState::Shoot))
            return FPSTarget::ReplaySkip;
    }
    return FPSTarget::Game;
}
