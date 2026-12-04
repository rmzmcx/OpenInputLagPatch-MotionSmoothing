#include <stdint.h>
#include <stdio.h>
#include "common.h"
#include "config.h"
#include "overlay.h"
#include "overlay_font.h"
#include "d3d9_overlay.h"
#include "present_diag.h"

D3D9Overlay* D3D9Overlay::Instance = nullptr;

// The frame rate the frames are actually presented at, for the display along the bottom of the
// screen (see overlay.h). It is measured from the presentations themselves - the game's own one
// and every extra frame the interpolation adds - so it shows what the display is really getting,
// not what the config asked for.
static unsigned int present_rate_count = 0;
static LARGE_INTEGER present_rate_freq = {};
static LARGE_INTEGER present_rate_since = {};
static double present_rate = 0.0;

// Where that frame rate is drawn, if the game pointed it at the right edge of its own picture
// rather than the right edge of the window (see overlay_set_present_rate_anchor). Zero width means
// the game said nothing and the window's right edge is used.
static int present_rate_right = 0;
static int present_rate_width = 0;

// Whether it goes right after the line the patch draws in the bottom left corner instead (see
// overlay_set_present_rate_follow_text)
static bool present_rate_follows_text = false;

bool overlay_present_rate_enabled() {
	return (Config::ShowOverlay & 1) != 0 &&
		(Config::Interpolation != 0 || Config::InterpolationFPS != 0);
}

double overlay_present_rate() {
	return present_rate;
}

void overlay_set_present_rate_anchor(int picture_right, int picture_width) {
	present_rate_right = picture_right;
	present_rate_width = picture_width;
}

void overlay_set_present_rate_follow_text(bool follow) {
	present_rate_follows_text = follow;
}

void overlay_set_render_time_text(const char* text, unsigned long color) {
	if (D3D9Overlay::Instance != nullptr) {
		D3D9Overlay::Instance->SetText("%s", text);
		D3D9Overlay::Instance->text_color = (D3DCOLOR)color;
	} else if (d3d8_overlay_active()) {
		d3d8_overlay_set_text(text, color);
	}
}

void overlay_mark_presentation() {
	// The first presentation only starts the clock; the rate needs a window to be measured over
	if (present_rate_freq.QuadPart == 0) {
		QueryPerformanceFrequency(&present_rate_freq);
		present_rate_since.QuadPart = 0;
	}

	LARGE_INTEGER now;
	QueryPerformanceCounter(&now);
	present_diag_mark_presentation((uint64_t)now.QuadPart);
	if (present_rate_since.QuadPart == 0) {
		present_rate_since = now;
		present_rate_count = 0;
		return;
	}

	present_rate_count++;
	const double elapsed = (double)(now.QuadPart - present_rate_since.QuadPart) /
		(double)present_rate_freq.QuadPart;
	if (elapsed >= 0.5) {
		const double measured = (double)present_rate_count / elapsed;
		// Smoothed a little so the number doesn't jump around every time it is worked out again
		present_rate = present_rate <= 0.0 ? measured : present_rate * 0.5 + measured * 0.5;
		present_rate_since = now;
		present_rate_count = 0;
	}
}

struct CUSTOMVERTEX {
    float pos[3];
    D3DCOLOR col;
    float uv[2];
};
#define D3DFVF_CUSTOMVERTEX (D3DFVF_XYZ|D3DFVF_DIFFUSE|D3DFVF_TEX1)

D3D9Overlay::D3D9Overlay(IDirect3DDevice9* device, int width, int height) {
    d3d9_device = device;
    window_width = width;
    window_height = height;
    memset(text_buffer, 0, sizeof(text_buffer));

    SetupRenderState();
    SetupResources();
    SetupAtlasUVTable();
}

D3D9Overlay::~D3D9Overlay() {
    if (d3d9_state_block != nullptr)
        d3d9_state_block->Release();
    if (d3d9_font_tex != nullptr)
        d3d9_font_tex->Release();
    if (d3d9_vertex_buf != nullptr)
        d3d9_vertex_buf->Release();
    if (d3d9_index_buf != nullptr)
        d3d9_index_buf->Release();
}

// Sets up the desired render state and caches it into a state block
void D3D9Overlay::SetupRenderState() {
    // From https://github.com/ocornut/imgui/blob/master/backends/imgui_impl_dx9.cpp
    // The game might rely on default values during initialization, so we'll save the default state
    IDirect3DStateBlock9* original_state = NULL;
    d3d9_device->CreateStateBlock(D3DSBT_ALL, &original_state);
    original_state->Capture();

    // Viewport and transforms (also applied on every draw, see SetupViewportAndTransforms)
    SetupViewportAndTransforms();

    // Setup render state: fixed-pipeline, alpha-blending, no face culling, no depth testing, fill mode, point sampling
    d3d9_device->SetPixelShader(NULL);
    d3d9_device->SetVertexShader(NULL);
    d3d9_device->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
    d3d9_device->SetRenderState(D3DRS_SHADEMODE, D3DRS_FILLMODE);
    d3d9_device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    d3d9_device->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    d3d9_device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    d3d9_device->SetRenderState(D3DRS_ZENABLE, FALSE);
    d3d9_device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    d3d9_device->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
    d3d9_device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    d3d9_device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    d3d9_device->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, TRUE);
    d3d9_device->SetRenderState(D3DRS_SRCBLENDALPHA, D3DBLEND_ONE);
    d3d9_device->SetRenderState(D3DRS_DESTBLENDALPHA, D3DBLEND_INVSRCALPHA);
    d3d9_device->SetRenderState(D3DRS_SCISSORTESTENABLE, TRUE);
    d3d9_device->SetRenderState(D3DRS_FOGENABLE, FALSE);
    d3d9_device->SetRenderState(D3DRS_RANGEFOGENABLE, FALSE);
    d3d9_device->SetRenderState(D3DRS_SPECULARENABLE, FALSE);
    d3d9_device->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    d3d9_device->SetRenderState(D3DRS_CLIPPING, TRUE);
    d3d9_device->SetRenderState(D3DRS_LIGHTING, FALSE);
    d3d9_device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
    d3d9_device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    d3d9_device->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    d3d9_device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
    d3d9_device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    d3d9_device->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
    d3d9_device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    d3d9_device->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    d3d9_device->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
    d3d9_device->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);

    // Save the current state
    d3d9_device->CreateStateBlock(D3DSBT_ALL, &d3d9_state_block);
    d3d9_state_block->Capture();

    // Restore the original state
    original_state->Apply();
    original_state->Release();
}

// Sets up the viewport and the transforms the overlay geometry is drawn with
void D3D9Overlay::SetupViewportAndTransforms() {
    // Viewport
    D3DVIEWPORT9 viewport = {};
    viewport.Width = window_width;
    viewport.Height = window_height;
    viewport.X = 0;
    viewport.Y = 0;
    viewport.MinZ = 0.0;
    viewport.MaxZ = 0.0;
    d3d9_device->SetViewport(&viewport);

    // Orthographic projection matrix
    float L = 0.5f;
    float R = window_width + 0.5f;
    float T = 0.5f;
    float B = window_height + 0.5f;
    D3DMATRIX mat_identity = { { { 1.0f, 0.0f, 0.0f, 0.0f,  0.0f, 1.0f, 0.0f, 0.0f,  0.0f, 0.0f, 1.0f, 0.0f,  0.0f, 0.0f, 0.0f, 1.0f } } };
    D3DMATRIX mat_projection =
    { { {
        2.0f / (R - L),    0.0f,               0.0f,  0.0f,
        0.0f,              2.0f / (T - B),     0.0f,  0.0f,
        0.0f,              0.0f,               0.5f,  0.0f,
        (L + R) / (L - R), (T + B) / (B - T),  0.5f,  1.0f
    } } };
    d3d9_device->SetTransform(D3DTS_WORLD, &mat_identity);
    d3d9_device->SetTransform(D3DTS_VIEW, &mat_identity);
    d3d9_device->SetTransform(D3DTS_PROJECTION, &mat_projection);
}

// Decompresses and loads the font atlas to an A8R8G8B8 texture and sets up other resources
// This is overkill but pretty much guaranteed to work on anything
void D3D9Overlay::SetupResources() {
    // Create a temporary texture for uploading texture data from CPU
    // Hardcoded size rounded up to the nearest power of two
    IDirect3DTexture9* temp_tex;
    auto ret = d3d9_device->CreateTexture(FONT_ATLAS_WIDTH_P2, FONT_ATLAS_HEIGHT_P2, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &temp_tex, NULL);
    if (FAILED(ret))
        panic_msgbox(UiMessage_TemporaryFontTextureCreateFailed, ret);

    // Map the texture into memory
    D3DLOCKED_RECT locked_rect;
    RECT target_rect = { 0, 0, FONT_ATLAS_WIDTH, FONT_ATLAS_HEIGHT };
    ret = temp_tex->LockRect(0, &locked_rect, &target_rect, 0);
    if (FAILED(ret))
        panic_msgbox(UiMessage_TemporaryFontTextureLockFailed, ret);

    // Decompress and load the font atlas
    size_t cur_pos = 0;
    char cur_byte = 0;
    unsigned bits_left = 0;
    for (int y = 0; y < FONT_ATLAS_HEIGHT; y++) {
        for (int x = 0; x < FONT_ATLAS_WIDTH; x++) {
            if (bits_left == 0) {
                cur_byte = compressed_font_atlas[cur_pos++];
                bits_left = 8;
            }
            ((uint32_t*)locked_rect.pBits)[y * (locked_rect.Pitch / 4) + x] = cur_byte & 0x80 ? 0xFFFFFFFF : 0x00000000;
            cur_byte <<= 1;
            bits_left -= 1;
        }
    }
    temp_tex->UnlockRect(0);

    // Create the final texture and copy the temporary texture to it
    ret = d3d9_device->CreateTexture(FONT_ATLAS_WIDTH_P2, FONT_ATLAS_HEIGHT_P2, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &d3d9_font_tex, NULL);
    if (FAILED(ret))
        panic_msgbox(UiMessage_FontTextureCreateFailed, ret);
    d3d9_device->UpdateTexture(temp_tex, d3d9_font_tex);

    // Clean up
    temp_tex->Release();

    // Set up the vertex and index buffer
    // Only supports a few characters since not much text is supposed to be written anyway
    // Dynamic vertex buffer resizing can be added later if needed
    // 1 is added for the background of the stuff
    ret = d3d9_device->CreateVertexBuffer((OVERLAY_MAX_CHARS + 1) * 4 * sizeof(CUSTOMVERTEX), D3DUSAGE_DYNAMIC,
        D3DFVF_CUSTOMVERTEX, D3DPOOL_DEFAULT, &d3d9_vertex_buf, NULL);
    if (FAILED(ret))
        panic_msgbox(UiMessage_VertexBufferCreateFailed, ret);
    ret = d3d9_device->CreateIndexBuffer((OVERLAY_MAX_CHARS + 1) * 2, D3DUSAGE_DYNAMIC, D3DFMT_INDEX16, D3DPOOL_DEFAULT,
        &d3d9_index_buf, NULL);
    if (FAILED(ret))
        panic_msgbox(UiMessage_IndexBufferCreateFailed, ret);
}

// Sets up the font atlas UV lookup table
void D3D9Overlay::SetupAtlasUVTable() {
    // Width of 8, height of 8, underhang of 4, and padding of 1
    for (int y = 0; y < 96 / 16; y++) {
        for (int x = 0; x < 16; x++) {
            atlas_uvs[y * 16 + x][0] = (x * 9.0f / (float)FONT_ATLAS_WIDTH) * (FONT_ATLAS_WIDTH / (float)FONT_ATLAS_WIDTH_P2);
            atlas_uvs[y * 16 + x][1] = (y * 13.0f / (float)FONT_ATLAS_HEIGHT) * (FONT_ATLAS_HEIGHT / (float)FONT_ATLAS_HEIGHT_P2);
        }
    }
    char_width = (8.0f / (float)FONT_ATLAS_WIDTH) * (FONT_ATLAS_WIDTH / (float)FONT_ATLAS_WIDTH_P2);
    char_height = (12.0f / (float)FONT_ATLAS_HEIGHT) * (FONT_ATLAS_HEIGHT / (float)FONT_ATLAS_HEIGHT_P2);
}

// Writes the geometry of one line of text, with its background, into the overlay's buffers, with
// its left edge at x_offset
int D3D9Overlay::UpdateBuffers(char* text, D3DCOLOR color, float x_offset) {
    // Get the length of the string
    auto text_len = strlen(text);
    if (text_len > OVERLAY_MAX_CHARS)
        panic_msgbox(UiMessage_TooManyCharacters);

    // Lock the buffers for writing
    CUSTOMVERTEX* vertex_data;
    d3d9_vertex_buf->Lock(0, (text_len + 1) * 4 * sizeof(CUSTOMVERTEX), (void**)&vertex_data, D3DLOCK_DISCARD);
    uint16_t* index_data;
    d3d9_index_buf->Lock(0, (text_len + 1) * 2 * 3 * sizeof(uint16_t), (void**)&index_data, D3DLOCK_DISCARD);

    // Calculate the offsets
    float padding = 1.0f;
    float bg_width = (float)text_len * 7.0f + padding * 2.0f;
    float y_offset = (float)window_height - 12.0f - padding * 2.0f;

    // Write the background geometry
    // HACK: The bottom right pixel of the atlas is set so I don't have to switch textures for this
    float epsilon = 0.0001f;
    float pixel_u = FONT_ATLAS_WIDTH / (float)FONT_ATLAS_WIDTH_P2 - epsilon;
    float pixel_v = FONT_ATLAS_HEIGHT / (float)FONT_ATLAS_HEIGHT_P2 - epsilon;
    auto bg_color = D3DCOLOR_COLORVALUE(0.0, 0.0, 0.0, 0.8);
    float bg_height = 12.0f + padding * 2.0f;
    vertex_data[0] = CUSTOMVERTEX{
        {x_offset + bg_width, y_offset + bg_height, 0.5},
        bg_color,
        {pixel_u + epsilon, pixel_v + epsilon}
    };
    vertex_data[1] = CUSTOMVERTEX{
        {x_offset + bg_width, y_offset, 0.5},
        bg_color,
        {pixel_u + epsilon, pixel_v}
    };
    vertex_data[2] = CUSTOMVERTEX{
        {x_offset, y_offset, 0.5},
        bg_color,
        {pixel_u, pixel_v}
    };
    vertex_data[3] = CUSTOMVERTEX{
        {x_offset, y_offset + bg_height, 0.5},
        bg_color,
        {pixel_u, pixel_v + epsilon}
    };
    index_data[0] = 0; index_data[1] = 1; index_data[2] = 3;
    index_data[3] = 1; index_data[4] = 2; index_data[5] = 3;

    // Write the text geometry
    size_t cur_vertex = 4;
    size_t cur_index = 6;
    float cur_xpos = 0.0;
    for (unsigned i = 0; i < text_len; i++) {
        // Ensure that this character is actually ASCII text
        // Incorrectly skipped but this is just a safeguard anyway
        if (text[i] < 32 || text[i] > 126)
            continue;

        float u = atlas_uvs[text[i] - 32][0];
        float v = atlas_uvs[text[i] - 32][1];
        vertex_data[cur_vertex + 0] = CUSTOMVERTEX{
            {x_offset + cur_xpos + padding + 8.0f, y_offset + padding * 2.0f + 12.0f, 0.5f},
            color,
            {u + char_width, v + char_height}
        };
        vertex_data[cur_vertex + 1] = CUSTOMVERTEX{
            {x_offset + cur_xpos + padding + 8.0f, y_offset + padding * 2.0f, 0.5},
            color,
            {u + char_width, v}
        };
        vertex_data[cur_vertex + 2] = CUSTOMVERTEX{
            {x_offset + cur_xpos + padding, y_offset + padding * 2.0f, 0.5},
            color,
            {u, v}
        };
        vertex_data[cur_vertex + 3] = CUSTOMVERTEX{
            {x_offset + cur_xpos + padding, y_offset + padding * 2.0f + 12.0f, 0.5},
            color,
            {u, v + char_height}
        };
        index_data[cur_index + 0] = (uint16_t)cur_vertex + 0;
        index_data[cur_index + 1] = (uint16_t)cur_vertex + 1;
        index_data[cur_index + 2] = (uint16_t)cur_vertex + 3;
        index_data[cur_index + 3] = (uint16_t)cur_vertex + 1;
        index_data[cur_index + 4] = (uint16_t)cur_vertex + 2;
        index_data[cur_index + 5] = (uint16_t)cur_vertex + 3;

        cur_vertex += 4;
        cur_index += 6;
        cur_xpos += 7.0f; // This is intentional, otherwise the text will be too spaced out
    }

    // Unlock the buffers
    d3d9_vertex_buf->Unlock();
    d3d9_index_buf->Unlock();

    return text_len + 1;
}

void D3D9Overlay::Draw() {
    // The overlay object stays alive while the setting is off, so it can be switched on from the
    // in-game settings without recreating the device resources.
    if (Config::ShowOverlay == 0) {
        text_buffer[0] = '\0';
        return;
    }

    // Save the current render state so the game's graphics don't get messed up
    IDirect3DStateBlock9* original_state = NULL;
    d3d9_device->CreateStateBlock(D3DSBT_ALL, &original_state);
    original_state->Capture();

    // Load the desired text rendering render state
    d3d9_state_block->Apply();

    // The game may have changed the viewport (the pause screens draw into a smaller area), and
    // state blocks don't carry it along, so put ours back before drawing
    SetupViewportAndTransforms();

    // Set the shared text pipeline up before either line. The present-rate line can be the only one
    // drawn, so it cannot rely on the render-time line having done this.
    d3d9_device->SetStreamSource(0, d3d9_vertex_buf, 0, sizeof(CUSTOMVERTEX));
    d3d9_device->SetIndices(d3d9_index_buf);
    d3d9_device->SetFVF(D3DFVF_CUSTOMVERTEX);
    d3d9_device->SetTexture(0, d3d9_font_tex);

    // The render-time line is only shown while the second bit of ShowOverlay is set. Clear the old
    // line on the frame it is switched off so it cannot keep drawing a stale value.
    if ((Config::ShowOverlay & 2) == 0)
        text_buffer[0] = '\0';
    // An empty text buffer still has the background quad in UpdateBuffers. Draw it only when there
    // is text, otherwise the present-rate-only mode leaves a small black block in the corner.
    if (text_buffer[0] != '\0') {
        auto rect_count = UpdateBuffers(text_buffer, text_color, 0.0f);

        d3d9_device->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, rect_count * 2 * 3, 0, rect_count * 2);
    }

    // The frame rate the frames are actually presented at, along the bottom of the screen
    // A game without interpolation never marks an extra presentation, so the measured rate stays
    // zero. Keep the line hidden until a real measurement exists instead of drawing "0.0 fps".
    if (overlay_present_rate_enabled() && present_rate > 0.0) {
        char rate_text[32];
        sprintf_s(rate_text, "%.1f fps", present_rate);
        // Right after the line above, at the right edge of the game's own picture, or at the right
        // edge of the window (see overlay.h)
        float rate_x;
        if (present_rate_follows_text) {
            // Right after the render time line, but at the left edge itself when that line isn't
            // drawn (see Config::ShowOverlay)
            rate_x = strlen(text_buffer) > 0 ? (float)strlen(text_buffer) * 7.0f + 2.0f + 6.0f : 0.0f;
        } else if (present_rate_width > 0) {
            // The game's own picture may be shown smaller or larger than it is drawn in, so the
            // edge it asked for moves with the window
            rate_x = (float)present_rate_right * (float)window_width / (float)present_rate_width;
        } else {
            rate_x = (float)window_width - ((float)strlen(rate_text) * 7.0f + 2.0f);
        }
        auto rect_count = UpdateBuffers(rate_text, D3DCOLOR_COLORVALUE(1.0, 1.0, 1.0, 0.9), rate_x);
        d3d9_device->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, rect_count * 2 * 3, 0, rect_count * 2);
    }

    // Restore the original render state
    original_state->Apply();
    original_state->Release();
}

void D3D9Overlay::SetText(const char* format, ...) {
    va_list args;
    va_start(args, format);
    vsprintf_s(text_buffer, format, args);
    va_end(args);
}
