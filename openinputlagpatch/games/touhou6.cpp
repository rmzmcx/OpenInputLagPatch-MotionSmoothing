// Touhou 6: Embodiment of Scarlet Devil v1.02h

#include <stdio.h>
#include <math.h>
#include <string.h>
#include "patch_util.h"
#include "limiter.h"
#include "d3d8_hook.h"
#include "overlay.h"
#include "tool_state.h"
#include "touhou6.h"
#include "config.h"
#include "player_interpolation.h"

using namespace Touhou6;

CEngine* CEngine::Instance = (CEngine*)0x006C6D18;
CWindowManager* CWindowManager::Instance = (CWindowManager*)0x006C6BD4;
CChainManager* CChainManager::Instance = (CChainManager*)0x0069D918;
CGame* CGame::Instance = (CGame*)0x0069BCA0;

// The frame interpolation below draws a frame from the calculation chain hook when it is on - see
// the stage 0 comment at the end of this file. These are the parts of it the hook itself needs.
static bool th6_interpolating;
static bool th6_drew_frame;
static void th6_begin_game_draw();
static void th6_draw_pass();
static void th6_collect_bullet_sprites();

static unsigned int th6_last_extra_presentations;

// HACK: This should actually be taking in a parameter and using that in place of CChainManager::Instance
// However, if I did that, the edi register gets corrupted by CChainManager::UpdateCalcChain
// ...and that causes a crash because "this" is saved in that register in the generated assembly for this function
// Doing it this way seems to work fine. More investigation required...
int __fastcall th6_update_calc_chain_hook() {
	auto engine = CEngine::Instance;
    // The device only exists after the game initialises D3D, so install lazily (idempotent).
    D3D8Hook::Install(engine->d3d8_device);
    Limiter::Tick();
    // The game scales every frame's logic by g_Supervisor.framerateMultiplier (0x6C6EC4). Its own
    // refresh rate detection sets it to 60 / rate from the frame rate the menus measured, and the
    // fullscreen branch replaces it with 0.8 whenever a frame took between 0.6 and 0.865 of a 60fps
    // frame. With OilP pacing the frames, a logic rate above 60 therefore still moved at 60, and the
    // menu history can leave a 0.857/0.8 behind even at 60 after a fast run - which also stops
    // ReplayManager from registering (it refuses below 0.99). vpatch skips the whole window/
    // fullscreen test at 0x420896 so the window branch's "framerateMultiplier = 1.0" runs in every
    // mode; writing the field does the same and covers the 60 case too.
    *(float*)0x006C6EC4 = 1.0f;
    // Notes which sprites the bullet manager draws, so only those get a texture of their own
    th6_collect_bullet_sprites();

    auto ret = CChainManager__UpdateCalcChain(CChainManager::Instance);
    if (ret != 0 && ret != -1 && engine->config.frameskip <= (int)CWindowManager::Instance->frames_skipped) {
        // The frame's own draw (see the frame interpolation comment below, which is where the
        // block lives now)
        if (th6_interpolating)
            th6_begin_game_draw();
        th6_draw_pass();
        th6_drew_frame = true;
    }

    return ret;
}

int __fastcall th6_window_update_hook() {
    // Skipping the window update while the window isn't active saves CPU, but the window
    // update is also what drives rendering, so with AlwaysBlt we have to keep calling it.
    if (!CWindowManager::Instance->activated && !Config::AlwaysBlt) {
        Sleep(16);
        return 0;
    }
    return CWindowManager__Update(CWindowManager::Instance);
}

// ---------------------------------------------------------------------------
// The frame rate the game measures for itself (vpatch's CalcFPS)
//
// Touhou 6 works its own frame rate out in DrawFpsCounter (0x423F3F): every frame it adds
// 1 + frameskipConfig to the counter at 0x6C6D08, and once half a second has gone by (taking the
// time from timeGetTime) it divides the counter by that time and clears it - that reading is what
// tells the game how much of the half second it lost, which it accumulates into 0x6C6ECC over
// 0x6C6ED0 (Supervisor::unk1b4 / unk1b8). Those two are the "processing rate" the results screen
// shows (ResultScreen.cpp:1670) and the value a replay records (ReplayManager.cpp:400); a window
// that a load or a scene change lands in reads as a slow one, and the run then carries that as lost
// frame rate for the rest of it.
//
// vpatch's CalcFPS=1 replaces that measurement: it takes over 0x423F45 (the first instruction of
// the counter, th06's own vpatch continues at 0x423FE7 with the frame rate its stub 60003DC0
// computed left in the game's fps variable). This does the same with the frame rate the limiter
// measured for itself (see Limiter::CountGameFrame): the game's counter and window are skipped, the
// game is handed that reading, and it carries on where it would have - which leaves its own
// accounting (and everything that reads it) with a run that never fell behind.
// ---------------------------------------------------------------------------
static void* th6_fps_continue(void* frame) {
    // The frame pointer this is handed is the game's own; a hook that gets the calling convention
    // wrong hands over something else entirely, which used to mean writing through it. Writing only
    // to something that can be a stack address keeps that mistake from becoming memory corruption.
    if ((size_t)frame < 0x10000)
        return (void*)0x00423FE7;
    // The counter the game adds to is left where its own code would have left it: cleared once the
    // window it belongs to is over
    *(unsigned int*)0x006C6D08 = 0;
    *(float*)((char*)frame - 0x0C) = Limiter::MeasuredFps();
    // Where vpatch continues: just before the game formats and draws the frame rate text, with the
    // per half second weighting (0x424001 on) left to run as the game wrote it
    return (void*)0x00423FE7;
}

static __declspec(naked) void th6_fps_hook() {
    // The game's own frame pointer, pushed the way the game's own calls pass their arguments (it
    // is what the fps variable is written through, see th6_fps_continue)
    __asm { push ebp }
    __asm { call th6_fps_continue }
    __asm { add esp, 4 }
    __asm { jmp eax }
}

// AnmManager::Draw3D (0x433590) takes the sprite's position from the AnmVm - a float - and rounds
// it to whole pixels on the way to the world matrix: x is loaded, frndint'd and stored back, and
// the rounded value becomes the matrix's translation (x - 0.5f, and -y + 0.5f for D3D's y axis).
// Every sprite drawn through Draw3D lands on that grid: the round bullets, the player's own shots,
// anything an Anm script draws without SET_AUTO_ROTATE.
//
// The rounding is one instruction per axis (0x433658 for x, 0x433693 for y, both `frndint`), and
// the half-pixel shift after it is what puts a sprite's centre on a pixel centre. Replacing those
// two instructions with NOPs leaves the value they loaded alone, so the matrix gets the float
// position with the same half-pixel shift. Nothing else in Draw3D turns a coordinate into an
// integer (the vertices are computed from the matrix), so the whole path follows the float.
//
// Draw2DRotated (0x432CC0), Draw2D (0x432AD0) and Draw3DRotated (0x433150) stay as they are. Draw3DRotated rounds
// the sprite's centre and its half sizes too, and then rotates the corners off that centre, so its
// corners are fractional either way.
static void th6_install_subpixel_sprites() {
    // The load in front of each frndint tells the two axes apart and catches a build where the
    // rounding sits somewhere else; the whole set is checked before anything is written.
    struct Site {
        DWORD address;
        BYTE loaded[6];
        const char *axis;
    };
    static const Site sites[] = {
        { 0x00433658, { 0xD9, 0x85, 0x3C, 0xFF, 0xFF, 0xFF }, "x" }, // fld [ebp-0C4h]
        { 0x00433693, { 0xD9, 0x85, 0x34, 0xFF, 0xFF, 0xFF }, "y" }, // fld [ebp-0CCh]
    };
    static const BYTE frndint[] = { 0xD9, 0xFC };

    for (unsigned int i = 0; i < sizeof(sites) / sizeof(sites[0]); i++) {
        const BYTE *site = (const BYTE *)sites[i].address;
        if (memcmp(site - sizeof(sites[i].loaded), sites[i].loaded, sizeof(sites[i].loaded)) != 0 ||
            memcmp(site, frndint, sizeof(frndint)) != 0) {
            printf("th06 Draw3D %s rounding at 0x%x doesn't look like a known one, skipping!\n",
                sites[i].axis, sites[i].address);
            return;
        }
    }

    BYTE nop[] = { 0x90, 0x90 };
    for (unsigned int i = 0; i < sizeof(sites) / sizeof(sites[0]); i++)
        patch_bytes(sites[i].address, nop, sizeof(nop));
    printf("th06 subpixel sprite positions installed (Draw3D keeps the fractional centre)\n");
}

// ---------------------------------------------------------------------------
// Packed textures for the bullets
// ---------------------------------------------------------------------------
//
// A bullet's rectangle sits edge to edge with its neighbours in etama3/etama4, so a fractional
// draw position makes the edge samples reach into the sprite next door. The sprites are copied,
// premultiplied, into one shared texture with transparent padding around each copy; the UV covers
// the padded copy but maps onto the original rectangle. A fractional draw then blends the sprite
// against nothing instead of against the neighbouring sprite, and the premultiplied colour keeps
// the edge brightness exact when the source blend is ONE. One texture keeps a run of bullet draws
// from switching textures at every sprite, the way th07 and th08 do it.
//
// Only the sprites the bullet manager actually draws get a copy; everything else keeps using the
// atlas exactly as before. The atlas itself is left alone and never released.
static const unsigned int th6_sprite_entry_size = 0x38;
static const unsigned int th6_sprite_entries = 2048;
static const unsigned int th6_anm_textures_offset = 0x1C110;
static const unsigned int th6_texture_entries = 264;
static const unsigned int th6_bt_slots = 640;        // MAX_ENEMY_BULLETS
static const unsigned int th6_bt_size = 0x5C4;       // sizeof(Bullet)
static const unsigned int th6_bt_state_offset = 0x5BE;
static unsigned char* th6_bt_manager = (unsigned char*)0x005A5FF8;

static bool th6_bullet_sprite[th6_sprite_entries];
static bool th6_bullet_atlas[th6_texture_entries];
static const unsigned int th6_bt_array_offset = 0x5600;
static const unsigned int th6_bullet_vm_size = 0x110;
static const unsigned int th6_vm_color_offset = 0x7C;
static const unsigned int th6_vm_flags_offset = 0x80;
static bool th6_in_bullet_draw;
static const int th6_pack_width = 1024;
static const int th6_pack_height = 1024;
static const int th6_pack_padding = 2;
static IDirect3DTexture8* th6_pack_texture;
static int th6_pack_slot = -1;
static int th6_pack_x, th6_pack_y, th6_pack_row;

struct Th6PackedSprite {
    unsigned char* copy;
    IDirect3DTexture8* atlas;
    float u_scale;
    float v_scale;
    float u_offset;
    float v_offset;
    bool failed;
};
static Th6PackedSprite th6_packed_sprites[th6_sprite_entries];

// The bullet manager only hands out the vms it draws itself. Sprites that belong to the same
// atlas are pulled in as well: a ring bullet is a circle plus a ring, and the ring can sit in a
// slot the manager does not reference directly, which is exactly where the streaking survived.
static void th6_collect_bullet_sprites() {
    unsigned char* manager = *(unsigned char**)0x006D4588;
    if (manager == nullptr)
        return;

    unsigned char* bullets = th6_bt_manager + th6_bt_array_offset;
    for (unsigned int i = 0; i < th6_bt_slots; i++) {
        unsigned char* bullet = bullets + i * th6_bt_size;
        if (*(unsigned short*)(bullet + th6_bt_state_offset) == 0)
            continue;
        for (unsigned int slot = 1; slot <= 4; slot++) {
            unsigned char* sprite =
                *(unsigned char**)(bullet + th6_bullet_vm_size * slot + 0xC0);
            if (sprite == nullptr)
                continue;
            unsigned int offset = (unsigned int)(sprite - manager);
            if (offset >= th6_sprite_entries * th6_sprite_entry_size)
                continue;
            if (offset % th6_sprite_entry_size != 0)
                continue;
            const unsigned int index = offset / th6_sprite_entry_size;
            const int texture_index = *(int*)sprite;
            if (texture_index < 0 || (unsigned int)texture_index >= th6_texture_entries)
                continue;
            th6_bullet_sprite[index] = true;
            th6_bullet_atlas[texture_index] = true;
        }
    }

    // Second pass: only the small sprites of that atlas (the ring bullet's circle and the ring
    // itself, both 16 pixels or less). The large bullets keep using the atlas as before.
    for (unsigned int i = 0; i < th6_sprite_entries; i++) {
        unsigned char* sprite = manager + i * th6_sprite_entry_size;
        const int texture_index = *(int*)sprite;
        if (texture_index < 0 || (unsigned int)texture_index >= th6_texture_entries)
            continue;
        if (!th6_bullet_atlas[texture_index])
            continue;
        const float width = *(float*)(sprite + 0x30);
        const float height = *(float*)(sprite + 0x2C);
        if (width <= 0.0f || height <= 0.0f || width > 16.0f || height > 16.0f)
            continue;
        th6_bullet_sprite[i] = true;
    }
}

static int th6_bullet_sprite_index(unsigned char* vm) {
    unsigned char* manager = *(unsigned char**)0x006D4588;
    if (manager == nullptr)
        return -1;

    const int sprite_id = *(const short*)(vm + 0xB0);
    if (sprite_id < 0 || (unsigned int)sprite_id >= th6_sprite_entries)
        return -1;
    unsigned char* sprite = *(unsigned char**)(vm + 0xC0);
    unsigned char* original = manager + (size_t)sprite_id * th6_sprite_entry_size;
    if (sprite != original && sprite != th6_packed_sprites[sprite_id].copy)
        return -1;
    return th6_bullet_sprite[sprite_id] ? sprite_id : -1;
}

static bool th6_vm_is_rotating(unsigned char* vm) {
    const float* rotation = (const float*)vm;
    return rotation[0] != 0.0f || rotation[1] != 0.0f || rotation[2] != 0.0f;
}

static bool th6_vm_is_bullet(unsigned char* vm) {
    unsigned char* bullets = th6_bt_manager + th6_bt_array_offset;
    if (vm < bullets || vm >= bullets + th6_bt_slots * th6_bt_size)
        return false;
    const unsigned int offset = (unsigned int)(vm - bullets) % th6_bt_size;
    // Only the head VM is the bullet itself. The four spawn/despawn VMs fade their vertex colour
    // out; premultiplying those would make the fade brighter than the game's own draw.
    return offset < th6_bullet_vm_size;
}

static bool th6_vm_uses_additive_color(unsigned char* vm) {
    return (*(const unsigned int*)(vm + th6_vm_flags_offset) & (1u << 3)) != 0;
}

static void th6_premultiply_vertex_color(unsigned char* vm) {
    unsigned int* color = (unsigned int*)(vm + th6_vm_color_offset);
    const unsigned int value = *color;
    const unsigned int a = value >> 24;
    if (a == 0xFF)
        return;
    const unsigned int r = (value >> 16) & 0xFF;
    const unsigned int g = (value >> 8) & 0xFF;
    const unsigned int b = value & 0xFF;
    if (r == a && g == a && b == a)
        return;
    *color = (a << 24) | (((r * a + 127) / 255) << 16) |
             (((g * a + 127) / 255) << 8) | ((b * a + 127) / 255);
}

static bool th6_bullet_blend_one;
static DWORD th6_bullet_base_src_blend = D3DBLEND_SRCALPHA;

static void th6_set_src_blend(bool one) {
    if (th6_bullet_blend_one == one)
        return;
    IDirect3DDevice8* device = CEngine::Instance->d3d8_device;
    if (device == nullptr)
        return;
    if (one)
        device->GetRenderState(D3DRS_SRCBLEND, &th6_bullet_base_src_blend);
    device->SetRenderState(D3DRS_SRCBLEND, one ? D3DBLEND_ONE : th6_bullet_base_src_blend);
    th6_bullet_blend_one = one;
}

static int th6_take_texture_slot(unsigned char* manager) {
    for (int i = (int)th6_texture_entries; i-- > 0;) {
        if (*(IDirect3DTexture8**)(manager + th6_anm_textures_offset + i * 4) == nullptr)
            return i;
    }
    return -1;
}

static bool th6_ensure_pack(unsigned char* manager) {
    if (th6_pack_texture == nullptr) {
        IDirect3DDevice8* device = CEngine::Instance->d3d8_device;
        if (device == nullptr)
            return false;
        if (device->CreateTexture(th6_pack_width, th6_pack_height, 1, 0, D3DFMT_A8R8G8B8,
                D3DPOOL_MANAGED, &th6_pack_texture) != D3D_OK) {
            th6_pack_texture = nullptr;
            return false;
        }
        D3DLOCKED_RECT target;
        if (th6_pack_texture->LockRect(0, &target, nullptr, 0) == D3D_OK) {
            for (int y = 0; y < th6_pack_height; y++)
                memset((unsigned char*)target.pBits + y * target.Pitch, 0,
                       (size_t)th6_pack_width * 4);
            th6_pack_texture->UnlockRect(0);
        }
    }

    if (th6_pack_slot < 0 || (unsigned int)th6_pack_slot >= th6_texture_entries ||
        *(IDirect3DTexture8**)(manager + th6_anm_textures_offset + th6_pack_slot * 4) !=
            th6_pack_texture) {
        const int slot = th6_take_texture_slot(manager);
        if (slot < 0)
            return false;
        th6_pack_slot = slot;
        *(IDirect3DTexture8**)(manager + th6_anm_textures_offset + slot * 4) = th6_pack_texture;
        for (unsigned int i = 0; i < th6_sprite_entries; i++) {
            if (th6_packed_sprites[i].copy != nullptr)
                *(int*)th6_packed_sprites[i].copy = slot;
        }
    }
    return true;
}

static bool th6_premultiply_row(
    unsigned char* dst, const unsigned char* src, int pixels, D3DFORMAT format) {
    if (format == D3DFMT_A4R4G4B4) {
        for (int i = 0; i < pixels; i++) {
            const unsigned int v = *(const unsigned short*)(src + i * 2);
            const unsigned int a = (v >> 12) & 0xF;
            unsigned char* out = dst + i * 4;
            out[0] = (unsigned char)(((v & 0xF) * a * 17 + 7) / 15);
            out[1] = (unsigned char)((((v >> 4) & 0xF) * a * 17 + 7) / 15);
            out[2] = (unsigned char)((((v >> 8) & 0xF) * a * 17 + 7) / 15);
            out[3] = (unsigned char)(a * 17);
        }
        return true;
    }
    if (format == D3DFMT_A1R5G5B5) {
        for (int i = 0; i < pixels; i++) {
            const unsigned int v = *(const unsigned short*)(src + i * 2);
            const unsigned int a = (v >> 15) & 1;
            unsigned char* out = dst + i * 4;
            out[0] = (unsigned char)(((v & 0x1F) * 255 / 31) * a);
            out[1] = (unsigned char)((((v >> 5) & 0x1F) * 255 / 31) * a);
            out[2] = (unsigned char)((((v >> 10) & 0x1F) * 255 / 31) * a);
            out[3] = (unsigned char)(a * 255);
        }
        return true;
    }
    if (format == D3DFMT_R5G6B5) {
        for (int i = 0; i < pixels; i++) {
            const unsigned int v = *(const unsigned short*)(src + i * 2);
            unsigned char* out = dst + i * 4;
            out[0] = (unsigned char)((v & 0x1F) * 255 / 31);
            out[1] = (unsigned char)(((v >> 5) & 0x3F) * 255 / 63);
            out[2] = (unsigned char)(((v >> 11) & 0x1F) * 255 / 31);
            out[3] = 0xFF;
        }
        return true;
    }
    if (format == D3DFMT_A8R8G8B8 || format == D3DFMT_X8R8G8B8) {
        const bool has_alpha = format == D3DFMT_A8R8G8B8;
        for (int i = 0; i < pixels; i++) {
            const unsigned int v = *(const unsigned int*)(src + i * 4);
            const unsigned int a = has_alpha ? ((v >> 24) & 0xFF) : 0xFF;
            unsigned char* out = dst + i * 4;
            out[0] = (unsigned char)(((v & 0xFF) * a + 127) / 255);
            out[1] = (unsigned char)((((v >> 8) & 0xFF) * a + 127) / 255);
            out[2] = (unsigned char)((((v >> 16) & 0xFF) * a + 127) / 255);
            out[3] = (unsigned char)a;
        }
        return true;
    }
    return false;
}

static bool th6_pack_sprite(
    unsigned char* manager, unsigned char* sprite, Th6PackedSprite& out) {
    const int texture_index = *(int*)sprite;
    if (texture_index < 0 || (unsigned int)texture_index >= th6_texture_entries)
        return false;

    IDirect3DTexture8* atlas = *(IDirect3DTexture8**)(manager + th6_anm_textures_offset + texture_index * 4);
    if (atlas == nullptr)
        return false;

    const int width = (int)(*(float*)(sprite + 0x30) + 0.5f);
    const int height = (int)(*(float*)(sprite + 0x2C) + 0.5f);
    const int left = (int)(*(float*)(sprite + 0x04) + 0.5f);
    const int top = (int)(*(float*)(sprite + 0x08) + 0.5f);
    if (width <= 0 || height <= 0 || width > 256 || height > 256)
        return false;

    D3DSURFACE_DESC description;
    if (atlas->GetLevelDesc(0, &description) != D3D_OK)
        return false;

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
        return false;
    }

    D3DLOCKED_RECT source_rect;
    if (atlas->LockRect(0, &source_rect, nullptr, D3DLOCK_READONLY) != D3D_OK)
        return false;

    if (!th6_ensure_pack(manager)) {
        atlas->UnlockRect(0);
        return false;
    }

    const int block_width = width + th6_pack_padding * 2;
    const int block_height = height + th6_pack_padding * 2;
    if (th6_pack_x + block_width > th6_pack_width) {
        th6_pack_x = 0;
        th6_pack_y += th6_pack_row;
        th6_pack_row = 0;
    }
    if (th6_pack_y + block_height > th6_pack_height) {
        atlas->UnlockRect(0);
        return false;
    }
    const int packed_x = th6_pack_x;
    const int packed_y = th6_pack_y;
    th6_pack_x += block_width;
    if (block_height > th6_pack_row)
        th6_pack_row = block_height;

    D3DLOCKED_RECT target_rect;
    if (th6_pack_texture->LockRect(0, &target_rect, nullptr, 0) != D3D_OK) {
        atlas->UnlockRect(0);
        return false;
    }

    for (int y = 0; y < height; y++) {
        const int sy = top + y;
        if (sy < 0 || sy >= (int)description.Height)
            continue;
        const int first = left < 0 ? -left : 0;
        int count = (int)description.Width - left - first;
        if (count > width)
            count = width;
        if (count <= 0)
            continue;
        unsigned char* target_row = (unsigned char*)target_rect.pBits +
                                    (packed_y + th6_pack_padding + y) * target_rect.Pitch +
                                    (packed_x + th6_pack_padding) * 4;
        const unsigned char* source_row =
            (const unsigned char*)source_rect.pBits + sy * source_rect.Pitch;
        if (!th6_premultiply_row(target_row + first * 4, source_row + (left + first) * bpp,
                count, description.Format)) {
            atlas->UnlockRect(0);
            th6_pack_texture->UnlockRect(0);
            return false;
        }
    }

    atlas->UnlockRect(0);
    th6_pack_texture->UnlockRect(0);

    if (out.copy == nullptr) {
        out.copy = (unsigned char*)malloc(th6_sprite_entry_size);
        if (out.copy == nullptr)
            return false;
    }
    memcpy(out.copy, sprite, th6_sprite_entry_size);
    *(int*)out.copy = th6_pack_slot;
    out.atlas = atlas;
    out.u_scale = (float)width / (float)th6_pack_width;
    out.v_scale = (float)height / (float)th6_pack_height;
    out.u_offset = (float)(packed_x + th6_pack_padding) / (float)th6_pack_width;
    out.v_offset = (float)(packed_y + th6_pack_padding) / (float)th6_pack_height;
    out.failed = false;
    return true;
}

static bool th6_ensure_packed_sprite(unsigned char* vm, int index) {
    unsigned char* manager = *(unsigned char**)0x006D4588;
    if (manager == nullptr)
        return false;

    if (index < 0 || (unsigned int)index >= th6_sprite_entries)
        return false;
    unsigned char* sprite = manager + (size_t)index * th6_sprite_entry_size;
    if (!th6_bullet_sprite[index])
        return false;

    const int texture_index = *(int*)sprite;
    if (texture_index < 0 || (unsigned int)texture_index >= th6_texture_entries)
        return false;

    IDirect3DTexture8* atlas =
        *(IDirect3DTexture8**)(manager + th6_anm_textures_offset + texture_index * 4);
    if (atlas == nullptr)
        return false;

    Th6PackedSprite& cached = th6_packed_sprites[index];
    bool rebuild = false;
    if (cached.atlas != atlas) {
        cached.atlas = atlas;
        cached.failed = false;
        rebuild = true;
    }
    if (cached.failed)
        return false;
    if (cached.copy != nullptr && !rebuild) {
        if (!th6_ensure_pack(manager))
            return false;
        *(void**)(vm + 0xC0) = cached.copy;
        return true;
    }
    if (!th6_pack_sprite(manager, sprite, cached)) {
        cached.failed = true;
        return false;
    }
    *(void**)(vm + 0xC0) = cached.copy;
    return true;
}

static void th6_bind_packed_texture(unsigned char* vm) {
    if (!th6_in_bullet_draw || !th6_vm_is_bullet(vm))
        return;
    if (th6_vm_uses_additive_color(vm))
        return;

    const int index = th6_bullet_sprite_index(vm);
    if (index < 0)
        return;
    Th6PackedSprite& packed = th6_packed_sprites[index];
    if (packed.copy == nullptr || *(void**)(vm + 0xC0) != packed.copy)
        return;
    unsigned char* manager = *(unsigned char**)0x006D4588;
    if (manager == nullptr)
        return;

    IDirect3DDevice8* device = CEngine::Instance->d3d8_device;
    if (device == nullptr)
        return;
    if (*(IDirect3DTexture8**)(manager + 0x210B8) != th6_pack_texture) {
        device->SetTexture(0, th6_pack_texture);
        *(IDirect3DTexture8**)(manager + 0x210B8) = th6_pack_texture;
    }
    D3DMATRIX matrix;
    memset(&matrix, 0, sizeof(matrix));
    matrix._11 = packed.u_scale;
    matrix._22 = packed.v_scale;
    matrix._33 = 1.0f;
    matrix._44 = 1.0f;
    matrix._31 = packed.u_offset;
    matrix._32 = packed.v_offset;
    device->SetTransform(D3DTS_TEXTURE0, &matrix);
    th6_set_src_blend(true);
}

static __declspec(naked) void th6_packed_texture_hook() {
    __asm {
        pushad
        mov eax, [ebp + 8]
        push eax
        call th6_bind_packed_texture
        add esp, 4
        popad
        // The instruction the jump displaced, then on with the draw
        mov ecx, [ebp + 0FFFFFF2Ch]
        mov eax, 0043387Bh
        jmp eax
    }
}

static void th6_install_bullet_textures() {
    static const BYTE site[] = { 0x8B, 0x8D, 0x2C, 0xFF, 0xFF, 0xFF };
    if (memcmp((void*)0x00433875, site, sizeof(site)) != 0) {
        printf("th06 Draw3D sprite branch at 0x433875 doesn't look like a known one, skipping!\n");
        return;
    }

    patch_jmp(0x00433875, th6_packed_texture_hook);

    // The pack has cleared texels around every copy, so the game's own WRAP mode can stay.
    printf("th06 bullet sprites packed into one premultiplied texture\n");
}

typedef int (__cdecl* Th6BulletDrawCallback)(void*);

// Runs the bullet manager's draw with the premultiplied-blend flag around it, and puts the
// source blend back before anything else in the draw chain runs.
static int __cdecl th6_bullet_draw_wrapper(void* manager) {
    static Th6BulletDrawCallback original = (Th6BulletDrawCallback)0x00416500;
    th6_in_bullet_draw = true;
    const int result = original(manager);
    th6_in_bullet_draw = false;
    th6_set_src_blend(false);
    return result;
}

static void th6_install_bullet_draw_wrapper() {
    *(void**)(0x005A5FD8 + 4) = (void*)&th6_bullet_draw_wrapper;
}

static void th6_restore_bullet_sprite(unsigned char* vm, int index) {
    unsigned char* manager = *(unsigned char**)0x006D4588;
    if (manager == nullptr || index < 0 || (unsigned int)index >= th6_sprite_entries)
        return;
    *(void**)(vm + 0xC0) = manager + (size_t)index * th6_sprite_entry_size;
}

// Draw3D rounds the sprite's centre before it builds the world matrix, and the subpixel patch removes
// that rounding. Text, the HUD, the player and everything else that is not a bullet still wants it:
// their positions are whole pixels by design, and letting them drift makes their edges sample
// outside their own rectangle. The rounding is put back at the entry for every VM outside the
// bullet array, so only bullets keep the float.
static void th6_apply_pixel_centres(unsigned char* vm) {
    unsigned char* manager = *(unsigned char**)0x006D4588;
    if (manager == nullptr) {
        th6_set_src_blend(false);
        return;
    }

    const int bullet_index = th6_bullet_sprite_index(vm);
    const bool bullet = th6_in_bullet_draw && th6_vm_is_bullet(vm);
    const bool premultiplied_bullet = bullet && bullet_index >= 0 &&
        !th6_vm_is_rotating(vm) && !th6_vm_uses_additive_color(vm);
    if (premultiplied_bullet && th6_ensure_packed_sprite(vm, bullet_index)) {
        th6_premultiply_vertex_color(vm);
        th6_set_src_blend(true);
        return;
    }
    th6_set_src_blend(false);

    // Rotating, additive and not-yet-copied bullets keep their fractional position as well, but
    // every other sprite gets the original rounding back.
    if (bullet) {
        th6_restore_bullet_sprite(vm, bullet_index);
        return;
    }

    float* pos = (float*)(vm + 0x90);
    pos[0] = rintf(pos[0]);
    pos[1] = rintf(pos[1]);
}

static __declspec(naked) void th6_draw3d_entry_hook() {
    __asm {
        pushad
        mov eax, [ebp + 8]
        push eax
        call th6_apply_pixel_centres
        add esp, 4
        popad
        // The instruction the jump displaced, then the rest of the prologue
        sub esp, 0D4h
        mov eax, 00433599h
        jmp eax
    }
}

static void th6_install_pixel_centre_restore() {
    static const BYTE original[] = { 0x81, 0xEC, 0xD4, 0x00, 0x00, 0x00 }; // sub esp, 0D4h
    if (memcmp((void*)0x00433593, original, sizeof(original)) != 0) {
        printf("th06 Draw3D prologue at 0x433593 doesn't look like a known one, skipping!\n");
        return;
    }

    patch_jmp(0x00433593, th6_draw3d_entry_hook);
    printf("th06 pixel centres restored outside the bullet atlases\n");
}

// The present hook records diagnostics whether interpolation is on or not. Interpolation adds the
// shot-spawn hook and tells an extra presentation to draw beyond the game's own one.
static void th6_install_present_hook();
static void th6_install_interpolation();

void th6_install_patches() {
	{
		// Skip the original frame limiter
		BYTE patch[] = { 0xE9, 0x9E, 0x00, 0x00, 0x00 };
		patch_bytes(0x004208ED, patch, sizeof(patch));
	}
	{
		// Skip original draw chain update logic
		BYTE patch[] = { 0xE9, 0xEE, 0x00 };
		patch_bytes(0x0042071A, patch, sizeof(patch));
	}
	{
		// Hook calc chain update
		// Shaves off 1 frame of input lag by calling calc chains BEFORE drawing
		patch_call(0x00420853, th6_update_calc_chain_hook);
	}
    {
        // Hook window updating
        // Avoid eating up CPU time while minimized
        patch_call(0x004204FF, th6_window_update_hook);
    }
    if (Config::FixInputGlitching) {
        // Fix input glitching
        BYTE patch[] = { 0x00, 0x00, 0x00, 0x00, 0x74 };
        patch_bytes(0x0041DC58, patch, sizeof(patch));

    }
    if (Config::AlwaysBlt) {
        // GameWindow::Render returns early when [this+8] (isAppActive) is 0, which stops
        // rendering entirely once the window loses focus and freezes the picture.
        // Turn that conditional jump into an unconditional one (same idea as vpatch's AlwaysBlt).
        BYTE patch[] = { 0xEB, 0x07 }; // jne 004206F9 -> jmp 004206F9
        patch_bytes(0x004206F0, patch, sizeof(patch));
    }
    if (Config::FixBulletPixelSnapping) {
        th6_install_subpixel_sprites();
        th6_install_pixel_centre_restore();
        th6_install_bullet_textures();
    }
    if (Config::CalcFPS) {
        // Replace the frame rate the game measures for itself (see the comment above)
        BYTE* site = (BYTE*)0x00423F45;
        if (site[0] == 0xA1 && *(DWORD*)(site + 1) == 0x006C6D10) {
            patch_jmp(0x00423F45, th6_fps_hook);
        } else {
            printf("th06 fps measurement at 0x423F45 doesn't look like a known one, skipping!\n");
        }
    }
    th6_install_present_hook();
    // The interpolation hooks stay installed whether the setting is on at startup or not, so the
    // in-game switch can turn the extra presentations on without restarting. The hook itself only
    // adds them while Limiter::PresentRate() is above zero (see th6_present_hook).
    th6_install_interpolation();
}

FPSTarget th6_replay_callback() {
    if (CEngine::Instance->state == 2 && CGame::Instance->is_replay) {
        if (CGame::Instance->pause_state != 0)
            return FPSTarget::Game;
        auto input = get_input();
        if (input & InputState::Focus)
            return FPSTarget::ReplaySlow;
        else if (input & (InputState::Skip | InputState::Shoot))
            return FPSTarget::ReplaySkip;
    }
    return FPSTarget::Game;
}

// ---------------------------------------------------------------------------
// Frame interpolation, stage 0: extra presentations
// ---------------------------------------------------------------------------
//
// A frame of this game, the way the patches above leave it:
//
//     Limiter::Tick()                    the patch's wait for the next frame ends here, at the top
//                                        of the calculation chain hook (0x420853)
//     Chain::RunCalcChain (0x41CA10)     the input is read at its head, by Supervisor_OnUpdate
//                                        (its chain priority is 0, see ChainPriorities.hpp)
//     [the frame's draw - see below]
//     GameWindow_Present (0x420B50)      the device's Present, and then
//                                        AnmManager::TakeScreenshotIfRequested (0x421A40), which
//                                        reads the back buffer back for the snapshot key
//
// The game's own draw of a frame is the block at 0x420720..0x420807 of GameWindow::Render
// (0x4206E0): a 640x480 viewport and a Clear when the config asks for one (0x420720 tests
// g_Supervisor.cfg.opts at 0x6C6E60, bits 3 and 4, which is ShouldForceBackbufferClear), BeginScene,
// Chain::RunDrawChain (0x41CAD0), EndScene, SetTexture(0, NULL). The patch jumps over the game's own
// copy of it (the branch at 0x42071A is made unconditional and lands at 0x42080D) and runs the same
// block from the calculation chain hook instead, which is what puts the calculation ahead of the
// drawing and takes the frame of input lag out (see the comment on that hook). The limiter paces the
// frame from the top of that hook, so what is left of a frame after the game's own present is where
// the extra presentations belong - the same shape th07, th08, th19 and th20 use.
//
// An extra presentation is therefore the whole calculation chain hook with its presentation taken
// out: wait until that presentation's moment, draw the block again, present. Nothing in the
// calculation chain runs for one, so the game's logic, its timers and its random numbers are
// untouched. The present calls at 0x420A01 and 0x420A0B (the two exits of GameWindow::Render) are
// taken over to place them.
//
// Three things have to be kept out of the extras:
//
//   - The game counts its own frame rate off the draw pass. DrawFpsCounter (0x423F3F, the draw chain
//     callback Supervisor_OnDraw at CHAIN_PRIO_DRAW_SUPERVISOR = 14) adds one plus the frame skip
//     setting to g_NumFramesSinceLastTime (0x6C6D08, 0x423F71..0x423F82) every pass, and once half a
//     second has gone by works the frame rate out of it (0x423F8A..0x423FE0) - that reading goes into
//     the "%.02ffps" text in the bottom right corner (sprintf at 0x423FF9 into g_FpsCounterBuffer,
//     0x6C6C08) and, while the game is in a menu, into how much frame rate the run lost
//     (g_Supervisor.unk1b4 at 0x6C6ECC and unk1b8 at 0x6C6ED0, 0x424001..0x4240B5, both of them
//     written from every pass with CalcFPS on). Their ratio is what the results screen shows
//     (ResultScreen.cpp:1670) and what a replay records (ReplayManager.cpp:400), so run once per
//     extra presentation and the run would carry frame rate it never lost. The state that function
//     works in is put back around every extra pass (th6_fps_state below), which leaves the game's
//     accounting exactly where its own pass left it and makes the extras draw the same frame rate
//     text that pass drew.
//   - The game's own frame skip (cfg.frameskipConfig, 0x6C6E4B, against CWindowManager's curFrame at
//     +0x10) can leave a frame with no draw pass at all: it then presents the picture it already had.
//     The extras have nothing of their own to draw in that frame, so they are left out of it (see
//     th6_drew_frame) and the game's own present simply runs at its own rate.
//   - Whatever the frame's own pass was started with has to be put back before an extra draws: the
//     pass writes state the next pass reads. See th6_begin_game_draw for what that state is here.
//
// On text, this game's draw passes are self-contained the way th07's and th08's are: the string list
// is drawn and then emptied inside the same pass (AsciiManager_OnDrawMenus, at draw chain priority
// 15, runs DrawStrings and then numStrings = 0), and what appends to it (the HUD at priority 11, the
// frame rate counter at 14) runs earlier in that same pass. So an extra pass draws the same text the
// game's own pass drew instead of stacking a copy of it on top.

// The device the frame is drawn with and presented through. The game reads it from here itself
// (0x420774, 0x420B5C): g_Supervisor.d3dDevice, i.e. CEngine::Instance + 8
static IDirect3DDevice8* th6_device() {
    return *(IDirect3DDevice8**)0x006C6D20;
}

// The game's own frame, the block described above, as one function: the calculation chain hook runs it
// for the frame's own draw, and every extra presentation runs it again. The draw chain takes no lock
// of its own, so it can be run from inside the frame the same way the game runs it.
//
// The Clear's colour is g_Stage.skyFog.color: the game reads it from 0x00487B60 in this very block
// (0x42078A) and again when it clears the depth buffer (0x41B857). g_Stage is 0x00487B10 and its
// skyFog starts at +0x48 (Stage.hpp), so the colour is at +0x50. g_Supervisor.viewport is at 0x6C6DE0
// (g_Supervisor is 0x6C6D18, viewport at +0xC8), which is the CEngine::viewport named here.
static void th6_draw_pass() {
    auto engine = CEngine::Instance;

    if (((engine->config.engine_flags >> 4) & 1) | ((engine->config.engine_flags >> 3) & 1)) {
        D3DVIEWPORT8 viewport;
        viewport.X = 0;
        viewport.Y = 0;
        viewport.Width = 640;
        viewport.Height = 480;
        viewport.MinZ = 0.0;
        viewport.MaxZ = 1.0;
        engine->d3d8_device->SetViewport(&viewport);
        engine->d3d8_device->Clear(0, 0, 3, *(D3DCOLOR*)0x00487B60, 1.0, 0);
        engine->d3d8_device->SetViewport(&engine->viewport);
    }
    engine->d3d8_device->BeginScene();
    if (Config::FixBulletPixelSnapping)
        th6_install_bullet_draw_wrapper();
    CChainManager__UpdateDrawChain(CChainManager::Instance);
    engine->d3d8_device->EndScene();
    engine->d3d8_device->SetTexture(0, 0);
    th6_set_src_blend(false);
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
struct Th6SceneState {
    D3DVIEWPORT8 game_viewport;   // g_Supervisor.viewport, 0x6C6DE0
    D3DVIEWPORT8 device_viewport; // as the device has it when the frame's own draw starts
    D3DMATRIX view;               // g_Supervisor.viewMatrix, 0x6C6D60
    D3DMATRIX projection;         // g_Supervisor.projectionMatrix, 0x6C6DA0
    D3DMATRIX device_view;
    D3DMATRIX device_projection;
    bool captured;
    bool has_transforms;
};
static Th6SceneState th6_scene;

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

// ---------------------------------------------------------------------------
// Frame interpolation, stage 1: the bullets
// ---------------------------------------------------------------------------
//
// The enemy bullets live in g_BulletManager (0x005A5FF8), in the 640 slots of BulletManager::bullets
// at manager+0x5600 (MAX_ENEMY_BULLETS, sizeof(Bullet) == 0x5C4; the manager adds 0x5600 to reach the
// array at 0x4149DD and 0x4149DD+... for each slot, 0x414A26). Unlike th07 and th08 there are no
// layer chains here: the manager's own draw (BulletManager_OnDraw, 0x416500) walks all 640 slots four
// times over - by the bullet's height and sprite, for the draw order: bulletHeight > 16, == 16 with
// the ring/ball sprite, == 16 with the others, and == 8 (BulletManager.cpp:1215-1269) - and draws
// every slot whose state (bullet+0x5BE, a 16 bit field, read at 0x416B5B) is not
// BULLET_STATE_INACTIVE. That is the set the extras project.
//
// Bullet::Draw in the later games is DrawBullet here (0x416B50): it picks the sprite by state (the
// spawn effect sprites for the spawning and despawning states, the bullet's own sprite otherwise),
// copies the bullet's own position into it (bullet+0x560 to the sprite's pos at +0x90, three floats,
// 0x416BBB..0x416BE5) and draws it. So, as in th07, a bullet needs no hook - its own position is
// moved before the extra pass and put back the moment the pass drew it, bit for bit rather than
// worked out backwards, which leaves the game's logic, its collision code and its random numbers with
// the positions they last read.
//
// How far a bullet moves in a frame is its velocity (bullet+0x56C, three floats) scaled by what it is
// doing at the time, times the frame's effective frame rate multiplier (this is the one thing in this
// game whose step is scaled by it):
//
//     BULLET_STATE_FIRED           pos += velocity                    (0x414xxx, BulletManager.cpp:876)
//     BULLET_STATE_SPAWNING_FAST   pos += velocity / 2.0f              (BulletManager.cpp:672)
//     BULLET_STATE_SPAWNING_NORMAL pos += velocity / 2.5f              (BulletManager.cpp:681)
//     BULLET_STATE_SPAWNING_SLOW   pos += velocity / 3.0f              (BulletManager.cpp:690)
//     BULLET_STATE_DESPAWNING      pos += velocity / 2.0f              (BulletManager.cpp:935)
//
// and each of those is multiplied by g_Supervisor.effectiveFramerateMultiplier (0x6C6EC0). Reading
// the velocity is what th07's bullets do and it is exact here as well: the update runs the bullet's
// velocity effects *before* the step (BulletManager.cpp:700-876: EX_SPEEDUP, EX_ACCELERATION,
// EX_VELOCITY, the angle changes and the bounces all rewrite the velocity first), so what the field
// holds when the update returns is the vector the step used - and a bullet that is not moving is
// left where it is.
//
// While the game has time stopped the whole update returns at its top - 0x4149E5 reads
// g_GameManager.isTimeStopped (0x69BCCC, GameManager+0x2C) and jumps straight to CONTINUE - so
// nothing moves, and neither do the extras: the bullets stay exactly where the game froze them.

static const unsigned int th6_bullets_max = 640;             // MAX_ENEMY_BULLETS
static const unsigned int th6_bullet_size = 0x5C4;           // sizeof(Bullet)
static const unsigned int th6_bullet_array_offset = 0x5600;  // BulletManager::bullets
static const unsigned int th6_bullet_pos_offset = 0x560;     // three floats
static const unsigned int th6_bullet_velocity_offset = 0x56C;
static const unsigned int th6_bullet_state_offset = 0x5BE;   // 16 bit
static const unsigned int th6_bullet_count_offset = 0xF5C04; // BulletManager::bulletCount
static unsigned char* th6_bullet_manager = (unsigned char*)0x005A5FF8; // g_BulletManager

// g_GameManager.isTimeStopped (0x69BCCC, GameManager+0x2C)
static unsigned char* th6_time_stopped = (unsigned char*)0x0069BCCC;

// g_Supervisor.effectiveFramerateMultiplier (0x6C6EC0, Supervisor+0x1A8): the factor the update
// scales every bullet's step by
static float* th6_effective_framerate = (float*)0x006C6EC0;

static unsigned char* th6_bullet_slot(unsigned int index) {
    return th6_bullet_manager + th6_bullet_array_offset + (size_t)index * th6_bullet_size;
}

// The fraction of a frame's step the update moves a bullet by in each of the states above
static float th6_bullet_step_scale(unsigned int state) {
    switch (state) {
        case 2: // BULLET_STATE_SPAWNING_FAST
        case 5: // BULLET_STATE_DESPAWNING
            return 0.5f;
        case 3: // BULLET_STATE_SPAWNING_NORMAL
            return 0.4f; // 1 / 2.5
        case 4: // BULLET_STATE_SPAWNING_SLOW
            return 1.0f / 3.0f;
        default: // BULLET_STATE_FIRED
            return 1.0f;
    }
}

// What the last extra presentation found and moved, for the diagnostics
static unsigned int th6_bullets_in_play;
static unsigned int th6_bullets_projected;
static unsigned int th6_bullets_managers_say;

// Where the bullets' positions were before they were moved, so they can be put back exactly
static unsigned char* th6_projected_bullets[th6_bullets_max];
static float th6_projected_positions[th6_bullets_max][3];
static unsigned int th6_projected_count;

static void th6_bullets_advance(float t) {
    th6_projected_count = 0;

    // Nothing moves while the game has time stopped (see the comment above), so neither do the extras
    if (*th6_time_stopped)
        return;

    const float multiplier = *th6_effective_framerate;

    for (unsigned int i = 0; i < th6_bullets_max; ++i) {
        unsigned char* bullet = th6_bullet_slot(i);

        const unsigned int state = *(const unsigned short*)(bullet + th6_bullet_state_offset);
        if (state == 0) // BULLET_STATE_INACTIVE
            continue;

        const float scale = th6_bullet_step_scale(state) * multiplier;
        float* pos = (float*)(bullet + th6_bullet_pos_offset);
        const float* velocity = (const float*)(bullet + th6_bullet_velocity_offset);

        th6_projected_bullets[th6_projected_count] = bullet;
        th6_projected_positions[th6_projected_count][0] = pos[0];
        th6_projected_positions[th6_projected_count][1] = pos[1];
        th6_projected_positions[th6_projected_count][2] = pos[2];
        ++th6_projected_count;

        pos[0] = pos[0] + velocity[0] * scale * t;
        pos[1] = pos[1] + velocity[1] * scale * t;
        pos[2] = pos[2] + velocity[2] * scale * t;
    }

    th6_bullets_in_play = th6_projected_count;
    th6_bullets_projected = th6_projected_count;
    th6_bullets_managers_say = *(unsigned int*)(th6_bullet_manager + th6_bullet_count_offset);
}

static void th6_bullets_undo() {
    for (unsigned int i = 0; i < th6_projected_count; ++i) {
        float* pos = (float*)(th6_projected_bullets[i] + th6_bullet_pos_offset);
        pos[0] = th6_projected_positions[i][0];
        pos[1] = th6_projected_positions[i][1];
        pos[2] = th6_projected_positions[i][2];
    }
    th6_projected_count = 0;
}

// ---------------------------------------------------------------------------
// Frame interpolation, stage 1: the player, its two orbs and its own shots
// ---------------------------------------------------------------------------
//
// All three are drawn from positions the draw copies into the sprite it is about to draw, so none of
// them needs a hook - what the extras move is what the draw reads:
//
//   - The player. Player_OnDrawHighPrio (0x429930) writes the sprite's position from the player's own
//     positionCenter (Player+0x440, two floats; the corner of the play field, which GameManager keeps
//     at 0x69D6DC/0x69D6E0, is added at 0x42996D..0x429994) and draws it with
//     AnmManager::Draw2D, then does the same for the orbs out of orbsPosition[0] and [1]
//     (Player+0x4A0 and +0x4AC, 0x4299F9..0x429AEB, drawn with AnmManager::Draw2DRotated, z = 0.491f). The
//     player moves with the input, the shot type's speed (and a bomb multiplier) and is clamped to
//     the movement area, and a death or a stage transition puts it somewhere else outright, so what
//     one frame moved it by is measured rather than read out of a velocity - the same thing th07 and
//     th08 do for theirs.
//   - The orbs are this game's familiars: two of them, drawn while the player has LEVEL_1 (power 8) or more
//     (Player.cpp:704: below that the game hides them, orbState = ORB_HIDDEN, and from 8 on it runs
//     ORB_UNFOCUSED / FOCUSING / FOCUSED / UNFOCUSING with focusMovementTimer) and placed from the
//     player's position with an offset that swings between 24 and 8 pixels out and 32 up as the focus
//     key is held. The shots of the shot types that have a spawnPositionIdx fire from them
//     (Player.cpp:75). Their step is not a velocity either: their offset moves with that little state
//     machine, so it is measured the same way the player's is.
//   - The player's own shots. DrawBullets (0x429B00) walks the 80 slots of Player::bullets
//     (Player+0xA28, sizeof(PlayerBullet) == 0x158) and draws the ones whose bulletState
//     (bullet+0x14E, 16 bit) is PLAYER_BULLET_STATE_FIRED, out of the slot's own sprite (the AnmVm at
//     the start of the slot, drawn with AnmManager::Draw3D); Player_OnDrawLowPrio (0x429B90) draws the
//     ones that have collided (state 2) the same way, as their explosion, out of the same sprite
//     (DrawBulletExplosions, 0x429BB0). What is drawn is therefore the sprite's own position
//     (slot+0x90), not the bullet's logical one (slot+0x110) - and that is what the extras move, so
//     nothing of the game's own state is written at all. The update keeps the two in step
//     (UpdatePlayerBullets, Player.cpp:933: sprite.pos.x = position.x += velocity.x * the frame rate
//     multiplier), but how far a shot actually went is the difference between two frames' drawn
//     positions, measured the way the player's is, which covers the shot types whose update places
//     them outright as well.
//
// The step of each is the difference to the position the frame before had, sampled once a frame where
// the game's own draw starts (th6_begin_game_draw) - after the calculation chain has run, which is
// where the positions are the ones the frame is drawn with. Nothing of this is written anywhere but
// those positions, and they are put back the moment the pass drew, so the game's logic, its
// collisions and its random numbers see exactly what they last read.
//
// A shot's drawn position that jumped further in one frame than anything can move is not projected
// across that jump: a slot that was free is given to a shot that was just spawned, which the
// once-a-frame sampling cannot see. The same guard th07 and th08 use (48 pixels, against the fastest
// of these shots' ten or so pixels a frame) catches most such jumps, but not a slot reused near the
// top of the play field, where the old shot and the new one can be within 48 pixels of each other.
// The spawner runs after the existing shots have been updated, so recording its free slots there
// identifies a same-frame reuse exactly (see th6_shots_note_spawn_pass).

static const unsigned int th6_player_position_offset = 0x440;      // Float3, two of them used
static const unsigned int th6_player_orb_positions_offset = 0x4A0; // D3DXVECTOR3[2]
static const unsigned int th6_player_bullets_offset = 0xA28;       // PlayerBullet[80]
static const unsigned int th6_player_bullet_size = 0x158;
static const unsigned int th6_player_bullet_sprite_pos_offset = 0x90; // the drawn position
static const unsigned int th6_player_bullet_state_offset = 0x14E;     // 16 bit
static const unsigned int th6_player_state_offset = 0x9E0;
static const unsigned int th6_player_orb_state_offset = 0x9E2;
static const unsigned int th6_player_bullets_max = 80;
static unsigned char* th6_player = (unsigned char*)0x006CA628;     // g_Player
static const unsigned int th6_orbs = 2;

// A shot cannot move anywhere near this far in a frame, so a step this big is a slot that was given
// to something else
static const float th6_shots_max_step = 48.0f;

// The player is moved by the input and then clamped to its movement area, which is a few pixels a
// frame at most (the character data's movement speeds are single digits, and a bomb multiplies them
// by at most two). A death, a respawn or a stage transition puts it somewhere else outright - Player
// ::Die moves it back to the respawn point at the bottom of the play field - and the orbs are placed
// from the player's position, so they jump with it. A frame that moved either of them further than
// anything can move is not projected across that jump, the same guard the shots have: the extras then
// draw them exactly where the frame's own pass drew them (at the respawn point) instead of a
// fraction of the way down to it, which showed as the player flashing at a spot just below the
// respawn point. th07 and th08 do not need this - their player is teleported the same way, but the
// extra presentations of the frame a death lands in did not read as a flash there.
static const float th6_player_max_step = 48.0f;

// Where one measured position was, and how far it moved over the frame (the draws set the z of
// everything here themselves, so only x and y are projected)
struct Th6Step {
    float last_x;
    float last_y;
    float step_x;
    float step_y;
    bool known;
};

static void th6_step(Th6Step* state, const float* pos, float limit) {
    if (state->known) {
        state->step_x = pos[0] - state->last_x;
        state->step_y = pos[1] - state->last_y;

        if (limit > 0.0f && state->step_x * state->step_x + state->step_y * state->step_y > limit * limit)
            state->step_x = state->step_y = 0.0f;
    } else {
        state->step_x = state->step_y = 0.0f;
        state->known = true;
    }

    state->last_x = pos[0];
    state->last_y = pos[1];
}

static Th6Step th6_player_step;
static Th6Step th6_orb_steps[th6_orbs];
static Th6Step th6_shot_steps[th6_player_bullets_max];
static bool th6_shot_free_before_spawn[th6_player_bullets_max];

// What the last extra presentation found, for the diagnostics (see th6_diag_dump)
static unsigned int th6_shots_in_play;
static unsigned int th6_shots_flying;
static unsigned int th6_shots_exploding;
static unsigned int th6_shots_projected;
static float th6_player_step_length;
static float th6_orb_step_lengths[th6_orbs];

// Called once a frame, from the frame's own draw
static void th6_player_measure() {
    const float* pos = (const float*)(th6_player + th6_player_position_offset);
    th6_step(&th6_player_step, pos, th6_player_max_step);
    th6_player_step_length = (float)sqrt((double)(th6_player_step.step_x * th6_player_step.step_x +
                                                  th6_player_step.step_y * th6_player_step.step_y));

    for (unsigned int orb = 0; orb < th6_orbs; ++orb) {
        th6_step(&th6_orb_steps[orb],
                 (const float*)(th6_player + th6_player_orb_positions_offset + orb * 12),
                 th6_player_max_step);
        th6_orb_step_lengths[orb] =
            (float)sqrt((double)(th6_orb_steps[orb].step_x * th6_orb_steps[orb].step_x +
                                 th6_orb_steps[orb].step_y * th6_orb_steps[orb].step_y));
    }
}

// Called immediately before Player::__shoot_bullets (0x429710). The shot update has already run,
// so every slot that is free here can only contain a new shot by the time the frame is measured.
static void th6_shots_note_spawn_pass() {
    for (unsigned int i = 0; i < th6_player_bullets_max; ++i) {
        const unsigned char* shot =
            th6_player + th6_player_bullets_offset + (size_t)i * th6_player_bullet_size;
        th6_shot_free_before_spawn[i] =
            *(const short*)(shot + th6_player_bullet_state_offset) == 0;
    }
}

static void th6_shots_measure() {
    th6_shots_in_play = 0;
    th6_shots_flying = 0;
    th6_shots_exploding = 0;

    for (unsigned int i = 0; i < th6_player_bullets_max; ++i) {
        unsigned char* shot = th6_player + th6_player_bullets_offset + (size_t)i * th6_player_bullet_size;
        const int state = *(const short*)(shot + th6_player_bullet_state_offset);
        const bool spawned_this_frame = th6_shot_free_before_spawn[i];
        th6_shot_free_before_spawn[i] = false;

        // A slot that is not in use is forgotten rather than measured across what was there before it:
        // the shot that gets it next has not moved at all yet (see the comment above)
        if (state == 0) {
            th6_shot_steps[i].known = false;
            continue;
        }

        ++th6_shots_in_play;
        if (state == 1)
            ++th6_shots_flying;
        else
            ++th6_shots_exploding;

        th6_step(&th6_shot_steps[i], (const float*)(shot + th6_player_bullet_sprite_pos_offset),
                 th6_shots_max_step);
        if (spawned_this_frame)
            th6_shot_steps[i].step_x = th6_shot_steps[i].step_y = 0.0f;
    }
}

typedef int (__cdecl* Th6ShootBullets)(void*);

// Replaces the call at 0x429199. The function itself is cdecl with the player pointer on the stack.
static int __cdecl th6_shoot_bullets_hook(void* player) {
    th6_shots_note_spawn_pass();
    return ((Th6ShootBullets)0x00429710)(player);
}

// What the last extra presentation moved, so it can be put back
static float th6_saved_player_pos[2];
static float th6_saved_orb_pos[th6_orbs][2];
static unsigned char* th6_moved_shots[th6_player_bullets_max];
static float th6_saved_shot_pos[th6_player_bullets_max][2];
static unsigned int th6_moved_shot_count;

// Extra presentations use the current control state and the character's speed table. The measured
// step is still recorded for diagnostics and attached sprites, but it is no longer the body
// interpolation path.
static bool th6_replay_next_input(unsigned int* input) {
    const unsigned char* manager = *(unsigned char* const*)0x006D3F18;
    if (manager == nullptr)
        return false;
    if (*(const int*)(manager + 0x08) != 1)
        return false;
    const unsigned char* records = *(unsigned char* const*)(manager + 0x48);
    if (records != nullptr && *(const unsigned int*)(records + 8) < 9999999)
        *input = *(const unsigned short*)(records + 12);
    else
        *input = *(const unsigned short*)0x0069D904;
    return true;
}

static PlayerInterpolation::Step th6_player_predicted_step() {
    PlayerInterpolation::Step step = { 0.0f, 0.0f };
    if (CEngine::Instance->state != 2)
        return step;

    unsigned int fresh_input;
    if (CGame::Instance->is_replay) {
        if (!th6_replay_next_input(&fresh_input))
            return step;
    } else {
        fresh_input = get_input();
    }
    const PlayerInterpolation::Controls after =
        PlayerInterpolation::StandardControls(fresh_input, InputState::Focus);

    step = PlayerInterpolation::FromSpeeds(after.direction, after.focus,
        *(const float*)(th6_player + 2548), *(const float*)(th6_player + 2552),
        *(const float*)(th6_player + 2556), *(const float*)(th6_player + 2560));
    step.x *= *(const float*)(th6_player + 2512) * *(const float*)0x006C6EC0;
    step.y *= *(const float*)(th6_player + 2516) * *(const float*)0x006C6EC0;
    const float* pos = (const float*)(th6_player + th6_player_position_offset);
    PlayerInterpolation::ClampStep(pos[0], pos[1], 8.0f, 376.0f, 16.0f, 432.0f, &step);
    return step;
}

static void th6_player_advance(float t) {
    float* pos = (float*)(th6_player + th6_player_position_offset);
    th6_saved_player_pos[0] = pos[0];
    th6_saved_player_pos[1] = pos[1];

    for (unsigned int orb = 0; orb < th6_orbs; ++orb) {
        float* orb_pos = (float*)(th6_player + th6_player_orb_positions_offset + orb * 12);
        th6_saved_orb_pos[orb][0] = orb_pos[0];
        th6_saved_orb_pos[orb][1] = orb_pos[1];
    }

    // The game's whole update returns while time is stopped, so the player and its orbs must stay
    // at the positions the game's own pass used. Do not read the current keys or interpolate them.
    if (*th6_time_stopped)
        return;

    const PlayerInterpolation::Step predicted = th6_player_predicted_step();
    const float extra_x = (predicted.x - th6_player_step.step_x) * t;
    const float extra_y = (predicted.y - th6_player_step.step_y) * t;
    pos[0] = pos[0] + predicted.x * t;
    pos[1] = pos[1] + predicted.y * t;

    for (unsigned int orb = 0; orb < th6_orbs; ++orb) {
        float* orb_pos = (float*)(th6_player + th6_player_orb_positions_offset + orb * 12);
        orb_pos[0] = orb_pos[0] + th6_orb_steps[orb].step_x * t + extra_x;
        orb_pos[1] = orb_pos[1] + th6_orb_steps[orb].step_y * t + extra_y;
    }
}

static void th6_player_undo() {
    float* pos = (float*)(th6_player + th6_player_position_offset);
    pos[0] = th6_saved_player_pos[0];
    pos[1] = th6_saved_player_pos[1];

    for (unsigned int orb = 0; orb < th6_orbs; ++orb) {
        float* orb_pos = (float*)(th6_player + th6_player_orb_positions_offset + orb * 12);
        orb_pos[0] = th6_saved_orb_pos[orb][0];
        orb_pos[1] = th6_saved_orb_pos[orb][1];
    }
}

static void th6_shots_advance(float t) {
    th6_moved_shot_count = 0;

    for (unsigned int i = 0; i < th6_player_bullets_max; ++i) {
        unsigned char* shot = th6_player + th6_player_bullets_offset + (size_t)i * th6_player_bullet_size;
        if (*(const short*)(shot + th6_player_bullet_state_offset) == 0)
            continue;

        float* pos = (float*)(shot + th6_player_bullet_sprite_pos_offset);
        th6_saved_shot_pos[th6_moved_shot_count][0] = pos[0];
        th6_saved_shot_pos[th6_moved_shot_count][1] = pos[1];
        pos[0] = pos[0] + th6_shot_steps[i].step_x * t;
        pos[1] = pos[1] + th6_shot_steps[i].step_y * t;
        th6_moved_shots[th6_moved_shot_count] = shot;
        ++th6_moved_shot_count;
    }

    th6_shots_projected = th6_moved_shot_count;
}

static void th6_shots_undo() {
    for (unsigned int n = 0; n < th6_moved_shot_count; ++n) {
        float* pos = (float*)(th6_moved_shots[n] + th6_player_bullet_sprite_pos_offset);
        pos[0] = th6_saved_shot_pos[n][0];
        pos[1] = th6_saved_shot_pos[n][1];
    }
    th6_moved_shot_count = 0;
}

// ---------------------------------------------------------------------------
// Frame interpolation, stage 1: the straight lasers
// ---------------------------------------------------------------------------
//
// The enemy lasers live in the same manager as the bullets, in the 64 slots of BulletManager::lasers
// at g_BulletManager+0xEC000 = 0x6921F8 (MAX_ENEMY_LASERS, sizeof(Laser) == 0x270; the update reaches
// them with 0x415DF7 `add eax, 0EC000h` and walks them with 0x415E14 `add edx, 270h`, the draw with
// 0x416521 and 0x41653E), with the flag that says a slot is in use at slot+0x258 (a 32 bit field,
// tested at 0x415E2A and 0x416554).
//
// BulletManager_OnDraw draws them before the bullets: it takes the slot, checks that flag, and works
// the sprite's position out of the laser's own geometry - the angle (slot+0x22C, fed to fsincos at
// 0x41657A) and the two ends it spans between, startOffset (slot+0x230) and endOffset (slot+0x234):
// the sprite is centred at startOffset + (endOffset - startOffset) / 2 (0x416586..0x4165A7, the 2.0f
// being the constant at 0x46A44C) away from the laser's own position (slot+0x220, x and y - the draw
// sets the sprite's z to 0 itself, so the laser's own z is not used) and the play field's corner is
// not added to it. When startOffset < 16 or the laser has stopped moving that pass it draws the
// glow at its base as well (BulletManager.cpp:1180-1215), which the draw works out of the same two
// offsets and the width, so it follows whatever those fields say.
//
// The update grows the laser by moving those two (BulletManager_OnUpdate, 0x415E38..0x415EB8:
// `endOffset += speed * the frame rate multiplier`, the speed being slot+0x240, and then
// `startOffset = endOffset - startLength`, the length being slot+0x238, clamped to 0), and works the
// length and width out into the sprite's own scale (slot+0x1C is scaleX = width / the sprite's width
// in pixels, slot+0x18 is scaleY = the length / its height, 0x415F21..0x415F5A); the offsets the
// draw reads are only ever read by the draw. So a laser is moved the way a bullet is, except that
// what moves is measured rather than read out of a speed: the frame's own movement of each of the
// fields the draw uses - the position's x and y, the angle, the two offsets and the sprite's two
// scales - is measured over a frame, and the extras add their fraction of it before the pass and put
// the fields back after it. That covers a laser that is still growing, one that has settled, one that
// is turning and one that is despawning (which shrinks it in the width) without the extras having to
// know which of those it is doing.
//
// A slot the game hands to a different laser between two samples is not projected across the jump,
// the same guard the bullets and the shots have. While the game has time stopped the laser update
// never runs either (the same return at the top of BulletManager_OnUpdate that freezes the bullets),
// so the measured step of a frozen laser is zero and the extras leave it where it is.

static const unsigned int th6_lasers_max = 64;                // MAX_ENEMY_LASERS
static const unsigned int th6_laser_size = 0x270;             // sizeof(Laser)
static const unsigned int th6_laser_array_offset = 0xEC000;   // from g_BulletManager
static const unsigned int th6_laser_pos_offset = 0x220;       // three floats, x and y used
static const unsigned int th6_laser_angle_offset = 0x22C;
static const unsigned int th6_laser_start_offset_offset = 0x230;
static const unsigned int th6_laser_end_offset_offset = 0x234;
static const unsigned int th6_laser_in_use_offset = 0x258;    // 32 bit, non-zero while in use
static const unsigned int th6_laser_scale_y_offset = 0x18;    // the sprite's length
static const unsigned int th6_laser_scale_x_offset = 0x1C;    // the sprite's width

// What is measured and projected per laser: its position, its angle, the two ends, and the two scales
// the update worked the length and the width out into
static const unsigned int th6_laser_fields = 7;

static const float th6_lasers_max_step = 48.0f;

static unsigned char* th6_laser_slot(unsigned int index) {
    // g_BulletManager (0x005A5FF8) - the bullets are in the same manager, so that is the address
    // named there as well
    return th6_bullet_manager + th6_laser_array_offset + (size_t)index * th6_laser_size;
}

static void th6_laser_read(unsigned int index, float* values) {
    const unsigned char* slot = th6_laser_slot(index);

    values[0] = *(const float*)(slot + th6_laser_pos_offset);
    values[1] = *(const float*)(slot + th6_laser_pos_offset + 4);
    values[2] = *(const float*)(slot + th6_laser_angle_offset);
    values[3] = *(const float*)(slot + th6_laser_start_offset_offset);
    values[4] = *(const float*)(slot + th6_laser_end_offset_offset);
    values[5] = *(const float*)(slot + th6_laser_scale_y_offset);
    values[6] = *(const float*)(slot + th6_laser_scale_x_offset);
}

static float th6_lasers_last[th6_lasers_max][th6_laser_fields];
static float th6_lasers_step[th6_lasers_max][th6_laser_fields];
static bool th6_lasers_used_last[th6_lasers_max];

static unsigned int th6_lasers_in_play;

// Called once a frame, from the frame's own draw, next to th6_shots_measure
static void th6_lasers_measure() {
    th6_lasers_in_play = 0;

    for (unsigned int i = 0; i < th6_lasers_max; ++i) {
        const bool in_use = *(const unsigned int*)(th6_laser_slot(i) + th6_laser_in_use_offset) != 0;
        float values[th6_laser_fields];
        th6_laser_read(i, values);

        const float step_x = values[0] - th6_lasers_last[i][0];
        const float step_y = values[1] - th6_lasers_last[i][1];
        const bool reused = (step_x * step_x + step_y * step_y) > th6_lasers_max_step * th6_lasers_max_step;

        if (in_use)
            ++th6_lasers_in_play;

        for (unsigned int f = 0; f < th6_laser_fields; ++f) {
            th6_lasers_step[i][f] = in_use && th6_lasers_used_last[i] && !reused
                                        ? values[f] - th6_lasers_last[i][f]
                                        : 0.0f;
            th6_lasers_last[i][f] = values[f];
        }
        th6_lasers_used_last[i] = in_use;
    }
}

static unsigned int th6_lasers_projected;
static unsigned int th6_lasers_moved[th6_lasers_max];
static float th6_lasers_saved[th6_lasers_max][th6_laser_fields];
static unsigned int th6_lasers_moved_count;

static void th6_lasers_advance(float t) {
    th6_lasers_moved_count = 0;

    for (unsigned int i = 0; i < th6_lasers_max; ++i) {
        unsigned char* slot = th6_laser_slot(i);
        if (*(const unsigned int*)(slot + th6_laser_in_use_offset) == 0)
            continue;

        float* fields[th6_laser_fields] = {
            (float*)(slot + th6_laser_pos_offset),
            (float*)(slot + th6_laser_pos_offset + 4),
            (float*)(slot + th6_laser_angle_offset),
            (float*)(slot + th6_laser_start_offset_offset),
            (float*)(slot + th6_laser_end_offset_offset),
            (float*)(slot + th6_laser_scale_y_offset),
            (float*)(slot + th6_laser_scale_x_offset),
        };

        for (unsigned int f = 0; f < th6_laser_fields; ++f) {
            th6_lasers_saved[th6_lasers_moved_count][f] = *fields[f];
            *fields[f] = *fields[f] + th6_lasers_step[i][f] * t;
        }
        th6_lasers_moved[th6_lasers_moved_count] = i;
        ++th6_lasers_moved_count;
    }

    th6_lasers_projected = th6_lasers_moved_count;
}

static void th6_lasers_undo() {
    for (unsigned int n = 0; n < th6_lasers_moved_count; ++n) {
        unsigned char* slot = th6_laser_slot(th6_lasers_moved[n]);
        float* fields[th6_laser_fields] = {
            (float*)(slot + th6_laser_pos_offset),
            (float*)(slot + th6_laser_pos_offset + 4),
            (float*)(slot + th6_laser_angle_offset),
            (float*)(slot + th6_laser_start_offset_offset),
            (float*)(slot + th6_laser_end_offset_offset),
            (float*)(slot + th6_laser_scale_y_offset),
            (float*)(slot + th6_laser_scale_x_offset),
        };

        for (unsigned int f = 0; f < th6_laser_fields; ++f)
            *fields[f] = th6_lasers_saved[n][f];
    }
    th6_lasers_moved_count = 0;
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

// MainMenu_OnDraw (0x439AD6) advances the main menu fade while it draws the dimming rectangle:
// numFramesSinceActive at g_MainMenu+0x820C goes up while framesActive (+0x8210) is set and down
// after it is cleared. Every extra presentation runs the draw chain again, so without this the
// fade advances once per presentation instead of once per game frame. Put the counter back to the
// value the game's own draw started with, let the extra advance it to the same value that draw
// ended with, then restore that value.
static const unsigned int th6_main_menu_address = 0x006D46C0;
static const unsigned int th6_main_menu_fade_frames = 0x820C;
static const unsigned int th6_main_menu_frames_active = 0x8210;

static int th6_main_menu_fade_begin() {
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

static void th6_main_menu_fade_end(int after) {
    *(int*)(th6_main_menu_address + th6_main_menu_fade_frames) = after;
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
static void th6_begin_game_draw() {
    IDirect3DDevice8* device = th6_device();

    th6_scene.captured = device != nullptr;
    th6_scene.has_transforms = false;
    if (device != nullptr) {
        device->GetViewport(&th6_scene.device_viewport);
        th6_scene.has_transforms =
            SUCCEEDED(device->GetTransform(D3DTS_VIEW, &th6_scene.device_view)) &&
            SUCCEEDED(device->GetTransform(D3DTS_PROJECTION, &th6_scene.device_projection));
    }
    th6_scene.game_viewport = *(D3DVIEWPORT8*)0x006C6DE0;
    th6_scene.view = *(D3DMATRIX*)0x006C6D60;
    th6_scene.projection = *(D3DMATRIX*)0x006C6DA0;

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
static void th6_extra_presentation(float t) {
    IDirect3DDevice8* device = th6_device();
    if (device == nullptr)
        return;

    // Put back what the frame's own draw was started with (see th6_begin_game_draw)
    if (th6_scene.captured) {
        *(D3DVIEWPORT8*)0x006C6DE0 = th6_scene.game_viewport;
        device->SetViewport(&th6_scene.device_viewport);
        // Both copies of the camera, the game's own (what the stage is projected with) and the
        // device's
        *(D3DMATRIX*)0x006C6D60 = th6_scene.view;
        *(D3DMATRIX*)0x006C6DA0 = th6_scene.projection;
        if (th6_scene.has_transforms) {
            device->SetTransform(D3DTS_VIEW, &th6_scene.device_view);
            device->SetTransform(D3DTS_PROJECTION, &th6_scene.device_projection);
        }
    }

    // The manager's caches do not describe the device any more (see th6_forget_anm_cache)
    th6_forget_anm_cache();

    // The frame's own pass drew against an empty depth buffer; this pass has to as well (the viewport
    // above is the one the game clears it with)
    th6_clear_depth_buffer(device);

    // The tool's overlay is drawn from the return of the draw chain inside this block, so it has to
    // know its frame is ready to be drawn again
    ToolState::ReadyToDraw();

    // Where the objects are a fraction of a frame on from here; put back right after the pass drew
    // them (see the stage 1 comments above)
    const bool interpolateBulletsAndLasers = Config::InterpolateBulletsAndLasers != FALSE;
    const bool interpolatePlayerBody = Config::InterpolatePlayerBody != FALSE;
    const bool interpolatePlayerShots = Config::InterpolatePlayerShots != FALSE;
    if (interpolateBulletsAndLasers) {
        th6_bullets_advance(t);
    }
    if (interpolatePlayerBody) {
        th6_player_advance(t);
    }
    if (interpolatePlayerShots) {
        th6_shots_advance(t);
    }
    if (interpolateBulletsAndLasers) {
        th6_lasers_advance(t);
    }
    const bool gameplay = CEngine::Instance->state == 2;
    const int player_state = *(const signed char*)(th6_player + th6_player_state_offset);
    const bool options_drawn =
        *(const signed char*)(th6_player + th6_player_orb_state_offset) != 0 &&
        (player_state == 0 || player_state == 3);
    InterpolationDiag::Report(
        gameplay && interpolatePlayerBody ? 1u : 0u,
        gameplay && interpolatePlayerBody && options_drawn ? 2u : 0u,
        gameplay && interpolatePlayerShots ? th6_shots_projected : 0u,
        gameplay && interpolateBulletsAndLasers ? th6_bullets_projected : 0u,
        gameplay && interpolateBulletsAndLasers ? th6_lasers_projected : 0u);

    // The game counts its own frame rate off this pass (see the comment above), so its state is put
    // back around it. The main menu fade counter is advanced by the same pass and has to be put
    // back as well.
    Th6FpsState fps;
    th6_fps_state_save(&fps);
    const int menu_fade = th6_main_menu_fade_begin();
    th6_draw_pass();
    th6_main_menu_fade_end(menu_fade);
    th6_fps_state_restore(&fps);

    if (interpolateBulletsAndLasers)
        th6_bullets_undo();
    if (interpolatePlayerBody)
        th6_player_undo();
    if (interpolatePlayerShots)
        th6_shots_undo();
    if (interpolateBulletsAndLasers)
        th6_lasers_undo();

    // Presented with the device's own Present, without the hooks other patches and tools put in front
    // of it (see d3d8_present_bypassing_hooks, the same thing th07, th08, th19 and th20 do): a tool's
    // present hook measures the input latency from the input poll to the next present, which only
    // means anything when there is one present per game frame - with the extras it would report a
    // fraction of a frame and take the extra presentations into the average. The patch's own overlay
    // is drawn from that path as well, so it stays on every presentation.
    d3d8_present_bypassing_hooks();
}

// Diagnostics: press U to write the presentation timing of the last frames to oilp_diag.txt (the same
// file name and ring buffer shape the th07 to th20 diagnostics use)
static const unsigned int th6_diag_frames_max = 300;
static const unsigned int th6_diag_presents_max = 8;
struct Th6DiagFrame {
    LARGE_INTEGER base;                                 // the game's own present of the frame
    unsigned int presents;
    LARGE_INTEGER present_time[th6_diag_presents_max];  // when each presentation happened
};
static Th6DiagFrame th6_diag_frames[th6_diag_frames_max];
static unsigned int th6_diag_count;
static LARGE_INTEGER th6_diag_perf_freq;

void th6_diag_dump() {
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

    unsigned int count = th6_diag_count < th6_diag_frames_max ? th6_diag_count : th6_diag_frames_max;
    unsigned int start = th6_diag_count < th6_diag_frames_max ? 0 : th6_diag_count % th6_diag_frames_max;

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
                Limiter::InterpolationExtrasAsked(), Limiter::InterpolationExtrasDropped(),
                gate_calls);
    }
    // The game's own frame rate accounting, from its own side (see Th6FpsState): the text it draws for
    // its frame rate, the pass count it is working on and the two accumulators its "processing rate"
    // comes out of. That count is added to once per draw pass, the extras included, and the two
    // accumulators are added to once per pass while the game is in a menu, so what the game itself
    // makes of them is what says whether putting the state back works: the text should read 60, the two
    // accumulators should be equal (0.00% lost, see ResultScreen.cpp:1670) and - with CalcFPS off - the
    // count should read about 30 (half a second of passes) rather than three times that. With CalcFPS
    // on the game's own counting is replaced (see the comment above), so the count stays cleared and
    // the text carries the frame rate the limiter measured.
    {
        float correction = *(float*)0x006C6ECC;
        float denominator = *(float*)0x006C6ED0;
        float lost = denominator != 0.0f ? (1.0f - (correction / denominator - 0.5f) * 2.0f) * 100.0f : 0.0f;
        fprintf(file, "game's own frame rate: \"%.16s\", count: %u, correction: %.4f/%.4f (%+.2f%%), "
                      "framerate multiplier: %.4f (effective %.4f)\n",
                (char*)0x006C6C08, *(unsigned int*)0x006C6D08, correction, denominator, lost,
                *(float*)0x006C6EC4, *(float*)0x006C6EC0);
    }
    fprintf(file, "frameskip config: %u, cur frame: %u\n",
            (unsigned int)*(unsigned char*)0x006C6E4B,
            (unsigned int)*(unsigned char*)(0x006C6BD4 + 0x10));
    // The bullets (see the stage 1 comment above): what the walk over the game's own 640 slots found,
    // which is what the frame's draw pass draws and what the extras project, and what the manager's
    // own counter says. The counter reads a few higher, and that is the update loop's own doing: it
    // counts a bullet as active before it gets to the end of the switch, so the ones it puts back to
    // BULLET_STATE_INACTIVE on the way there (out of bounds and done despawning) stay in the count it
    // leaves behind.
    fprintf(file, "bullets: %u in play, %u projected forward (last presentation)\n",
            th6_bullets_in_play, th6_bullets_projected);
    fprintf(file, "bullets: the manager's own count says %u (the update's count, taken before it "
                  "turns the bullets it removes off)\n", th6_bullets_managers_say);
    // The player, its orbs and its own shots (see their stage 1 comment above): how far the frame's
    // own pass moved the player and the two orbs, which is what the extras project them by, and what
    // the three states of the shot slots add up to - the drawn ones are the flying and the exploding
    fprintf(file, "player: %.2f px a frame (measured over the frames recorded)\n", th6_player_step_length);
    fprintf(file, "orbs: %.2f/%.2f px a frame (measured; this game shows them from power 8 on)\n",
            th6_orb_step_lengths[0], th6_orb_step_lengths[1]);
    fprintf(file, "shots: %u in play (%u flying, %u exploding), %u projected forward "
                  "(last presentation)\n",
            th6_shots_in_play, th6_shots_flying, th6_shots_exploding, th6_shots_projected);
    // The lasers (see their stage 1 comment above): their slots are in the same manager as the
    // bullets, and the flag that says a slot is in use is the game's own
    fprintf(file, "lasers: %u in play, %u projected forward (last presentation)\n",
            th6_lasers_in_play, th6_lasers_projected);
    double presents = 0.0;
    double first = 0.0;
    double last = 0.0;
    for (unsigned int i = 0; i < count; ++i) {
        const Th6DiagFrame& frame = th6_diag_frames[(start + i) % th6_diag_frames_max];
        fprintf(file, "frame %4u: %u present(s)", i, frame.presents);
        for (unsigned int p = 0; p < frame.presents && p < th6_diag_presents_max; ++p)
            fprintf(file, " [%u] %.2fms", p,
                    (double)(frame.present_time[p].QuadPart - frame.base.QuadPart) * 1000.0 /
                        (double)th6_diag_perf_freq.QuadPart);
        fprintf(file, "\n");
        presents += frame.presents;
        if (i == 0)
            first = (double)frame.base.QuadPart;
        last = (double)frame.base.QuadPart;
    }
    if (last > first && count > 0)
        fprintf(file, "average: %.3f presents per frame, %.1f presentations per second\n",
                presents / (double)count,
                presents * (double)th6_diag_perf_freq.QuadPart / (last - first));

    fclose(file);
    printf("Wrote oilp_diag.txt\n");
}

// Presents the frame the game just drew, and then the extra presentations the config asked for. The
// game calls this from the two exits of GameWindow::Render (0x420A01 and 0x420A0B); both are plain
// calls to the static GameWindow_Present (0x420B50), which takes no arguments (0x420B50 has no
// `mov [ebp-x], ecx`, and its callers push nothing but the device they read themselves).
static void th6_present_hook() {
    th6_last_extra_presentations = 0;
    if (th6_diag_perf_freq.QuadPart == 0)
        QueryPerformanceFrequency(&th6_diag_perf_freq);

    LARGE_INTEGER base;
    QueryPerformanceCounter(&base);

    // The game's own presentation of this frame, exactly as it always ran it. The back buffer read-back
    // its snapshot key does happens inside it, before any of the extras below draw over it.
    static auto th6_game_present = (void(__cdecl*)())0x00420B50;
    th6_game_present();

    // The game's own work of this frame ends here as far as the overlay is concerned: everything below
    // is the patch presenting the same frame again
    Limiter::MarkFrameWorkEnd();

    // The tool has drawn its frame by now: the other half of watching for its frame state
    ToolState::WatchFrameDrawn();

    LARGE_INTEGER present_time[th6_diag_presents_max] = {};
    unsigned int presents = 1;
    present_time[0] = base;

    // The extras have nothing to draw in a frame the game didn't (see the frame skip note above), and
    // nothing to add while the presents are being thinned out - that is there to keep a frame rate above
    // the display's from being throttled by its presents, and extras would undo it
    if (th6_interpolating && th6_drew_frame && Limiter::InterpolationAllowed()) {
        double rate = Limiter::PresentRate();
        if (rate > 0.0) {
            static bool rate_printed = false;
            if (!rate_printed) {
                rate_printed = true;
                printf("Frame interpolation: %.1f presentations per second (%.2f per game frame)\n",
                       rate, rate / Limiter::game_fps);
            }
        }

        LARGE_INTEGER spacing;
        unsigned int extras = Limiter::ExtraPresentations(rate, spacing);
        th6_last_extra_presentations = extras;
        unsigned int dropped = 0;

        // Where the game's own part of this frame started, so the extras can tell whether they still fit
        // before the next frame is due
        LARGE_INTEGER frame_start = Limiter::FrameStart();
        LARGE_INTEGER frame_wait = Limiter::FrameWait();
        LARGE_INTEGER game_work;
        game_work.QuadPart = base.QuadPart - frame_start.QuadPart;

        if (extras > 0 && spacing.QuadPart > 0) {
            // The presentations can't run past the end of the frame either: the limiter starts the next
            // frame one frame after this one started, and a frame that overruns it makes it fall behind
            // (and resync). An extra presentation costs about as much as the game's own pass did, so the
            // ones that wouldn't fit are dropped - the frame is then presented fewer times, but never
            // late.
            bool has_deadline = frame_start.QuadPart > 0 && game_work.QuadPart > 0;
            LARGE_INTEGER deadline;
            deadline.QuadPart = frame_start.QuadPart + frame_wait.QuadPart;

            for (unsigned int k = 1; k <= extras; ++k) {
                LARGE_INTEGER target;
                target.QuadPart = base.QuadPart + spacing.QuadPart * (LONGLONG)k;
                if (has_deadline && target.QuadPart + game_work.QuadPart > deadline.QuadPart) {
                    ++dropped;
                    continue;
                }

                Limiter::WaitUntil(target);

                if (presents < th6_diag_presents_max)
                    QueryPerformanceCounter(&present_time[presents]);
                ++presents;

                // Where this presentation sits between the game's own one and the next one: the
                // presentations of one game frame are spread evenly over it, so the k-th of extras + 1 of
                // them draws the state k/(extras + 1) frames along
                th6_extra_presentation((float)k / (float)(extras + 1));
            }
        }
        Limiter::NoteInterpolationExtras(extras, dropped);
    }

    th6_drew_frame = false;

    // Record the frame for the diagnostics
    {
        Th6DiagFrame& frame = th6_diag_frames[th6_diag_count % th6_diag_frames_max];
        frame.base = base;
        frame.presents = presents;
        for (unsigned int p = 0; p < th6_diag_presents_max; ++p)
            frame.present_time[p] = p < presents ? present_time[p] : present_time[0];
        ++th6_diag_count;
    }

}    


// Takes over the two present calls the frame ends with. These run diagnostics even with interpolation
// disabled; th6_present_hook adds extra presentations only while th6_interpolating is on.
static void th6_install_present_hook() {
    bool installed = false;
    {
        // call 0x420B50, GameWindow_Present (0x420A01) - the exit the fullscreen path takes when the
        // game's own frame skip setting says enough of this frame has been drawn, which then goes round
        // to draw again
        BYTE* site = (BYTE*)0x00420A01;
        if (site[0] == 0xE8 && *(DWORD*)(site + 1) == 0x00420B50 - (0x00420A01 + 5)) {
            patch_call(0x00420A01, th6_present_hook);
            installed = true;
        } else {
            printf("th06 present call at 0x420A01 doesn't look like a known one, skipping!\n");
        }
    }
    {
        // call 0x420B50, GameWindow_Present (0x420A0B) - the exit a normal frame takes, which ends the
        // frame there (effectiveFramerateMultiplier, curFrame = 0, g_TickCountToEffectiveFramerate++)
        BYTE* site = (BYTE*)0x00420A0B;
        if (site[0] == 0xE8 && *(DWORD*)(site + 1) == 0x00420B50 - (0x00420A0B + 5)) {
            patch_call(0x00420A0B, th6_present_hook);
            installed = true;
        } else {
            printf("th06 present call at 0x420A0B doesn't look like a known one, skipping!\n");
        }
    }
    if (installed)
        printf("th06 diagnostics: present hook installed\n");
}

// Takes over the player shot spawn and enables the extra presentations.
static void th6_install_interpolation() {
    {
        // call 0x429710, Player::__shoot_bullets (0x429199). Its entry is after the existing shots
        // have been updated, so this records exactly which slots the spawner may fill this frame.
        BYTE* site = (BYTE*)0x00429199;
        if (site[0] == 0xE8 && *(DWORD*)(site + 1) == 0x00429710 - (0x00429199 + 5)) {
            patch_call(0x00429199, th6_shoot_bullets_hook);
        } else {
            printf("th06 player shot spawn at 0x429199 doesn't look like a known one, skipping!\n");
        }
    }
    {
        // The overlay's readouts are Config::ShowOverlay's business rather than the interpolation's,
        // and which of them are shown is set once in Limiter::Initialize: the rate the frames are
        // actually presented at is counted by the D3D8 hook, which sees every present, so it works
        // with the interpolation off as well.
    }

    // From here on the calculation chain hook draws the frame (see the stage 0 comment above)
    th6_interpolating = true;

    printf("Frame interpolation: th06 extra presentations installed (setting %d)\n", Config::Interpolation);
}
