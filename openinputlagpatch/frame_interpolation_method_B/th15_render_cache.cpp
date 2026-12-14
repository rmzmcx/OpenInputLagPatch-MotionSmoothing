#include <stdio.h>
#include <string.h>
#include "games/touhou15_render.h"
#include "patch_util.h"
#include "d3d9_hook.h"
#include "overlay.h"
#include "tool_state.h"
#include <algorithm>
#include "limiter.h"
#include "config.h"
#include "d3d9_layers.h"

using namespace D3D9Layers;

static std::vector<void*> th15_dynamic_vms;

// Frame interpolation: default-frame layer cache
// ---------------------------------------------------------------------------

static const size_t th15_sprite_manager = 0x00503C18;
static const size_t th15_anm_render_state = 0x187FBA0;
static const size_t th15_anm_render_state_size = 0x0E;
static const size_t th15_anm_queue_origin_x = 0xD0;
static const size_t th15_anm_queue_origin_y = 0xD4;
struct Th15SavedAnmState {
	void* manager;
	BYTE render_state[th15_anm_render_state_size];
	DWORD queue_origin[2];
	void* clipping_camera;
	DWORD camera_aux;
	DWORD depth_write_gate;
	DWORD manual_clear;
};

struct Th15DynamicOp {
	unsigned int kind;
	void* first;
	void* second;
};

struct Th15DynamicGroup {
	SavedDeviceState device_state;
	Th15SavedAnmState anm_state;
	float shake[2];
};

struct Th15ReplayBatch {
	SavedDeviceState state;
	std::vector<BYTE> vertices;
	Primitive primitive;
};

enum Th15RenderOpType {
	Th15OpGroupBegin,
	Th15OpDynamic,
	Th15OpGroupEnd,
	Th15OpStaticLayer,
	Th15OpEffectLayer,
	Th15OpTargetBase,
	Th15OpCompositionBatch,
};

struct Th15RenderOp {
	unsigned int type;
	unsigned int index;
};

struct Th15TargetBase {
	RenderTexture image;
	IDirect3DSurface9* target;
	IDirect3DSurface9* depth;
	D3DVIEWPORT9 viewport;
	RECT scissor;
	DWORD scissor_test;
};

enum Th15DynamicKind {
	Th15DynamicTask,
	Th15DynamicAnmVm,
	Th15DynamicEnemyVm630,
	Th15DynamicEnemyVm28,
	Th15DynamicLaser,
};

static std::vector<LayerState> th15_layer_pool;
static std::vector<Th15DynamicGroup> th15_dynamic_groups;
static std::vector<Th15ReplayBatch> th15_batch_pool;
static std::vector<Th15TargetBase> th15_target_pool;
static RenderTexture th15_full_frame;
static std::vector<Th15RenderOp> th15_render_ops;
static std::vector<Th15DynamicOp> th15_dynamic_ops;
static size_t th15_layer_count;
static size_t th15_replay_batch_count;
static size_t th15_target_count;
static unsigned int th15_active_layer;
static unsigned int th15_current_dynamic_group;
static bool th15_capture_active;
static bool th15_extra_replaying;
static bool th15_current_task_dynamic;
static bool th15_layer_active;
static bool th15_dynamic_group_active;
static bool th15_first_dynamic;
static bool th15_frame_failed;
static bool th15_hooks_ready;
static bool th15_render_cache_ready;
static bool th15_extra_draw_failed;
static bool th15_overlay_mask_capture;
static unsigned int th15_cache_width;
static unsigned int th15_cache_height;
static unsigned int th15_composition_depth;

enum Th15DrawGroup {
	Th15DrawGroupNone,
	Th15DrawGroupStatic,
	Th15DrawGroupDynamic,
};

static unsigned int th15_current_draw_group;

// The original camera setup (0x44DEF0, object 0x4E7C68) also sets the sprite
// queue origin. Restoring the D3D view and projection alone misses that offset.
static void th15_save_anm_state(Th15SavedAnmState& state) {
	state = {};
	state.manager = *(void**)th15_sprite_manager;
	state.clipping_camera = *(void**)0x004E7EC0;
	state.camera_aux = *(DWORD*)0x004E7EC4;
	state.depth_write_gate = *(DWORD*)0x004E81E8;
	state.manual_clear = *(DWORD*)0x004E81E4;
	if (state.manager != nullptr) {
		memcpy(state.render_state, (const char*)state.manager + th15_anm_render_state,
			th15_anm_render_state_size);
		state.queue_origin[0] =
			*(DWORD*)((char*)state.manager + th15_anm_queue_origin_x);
		state.queue_origin[1] =
			*(DWORD*)((char*)state.manager + th15_anm_queue_origin_y);
	}
}

static void th15_restore_anm_state(const Th15SavedAnmState& state) {
	*(void**)0x004E7EC0 = state.clipping_camera;
	*(DWORD*)0x004E7EC4 = state.camera_aux;
	*(DWORD*)0x004E81E8 = state.depth_write_gate;
	*(DWORD*)0x004E81E4 = state.manual_clear;
	if (state.manager != nullptr) {
		memcpy((char*)state.manager + th15_anm_render_state, state.render_state,
			th15_anm_render_state_size);
		*(DWORD*)((char*)state.manager + th15_anm_queue_origin_x) =
			state.queue_origin[0];
		*(DWORD*)((char*)state.manager + th15_anm_queue_origin_y) =
			state.queue_origin[1];
	}
}

// The original draw consumes and clears the two shake offsets at 0x4E7E90.
// Diagnostics showed that reusing the cleared values left only the original picture
// displaced. Each dynamic group records its own offsets. Restore the caller's offsets
// after replay so the last group's shake cannot leak into the next frame.
static void th15_save_shake(float shake[2]) {
	shake[0] = *(float*)0x004E7E90;
	shake[1] = *(float*)0x004E7E94;
}

static void th15_restore_shake(const float shake[2]) {
	*(float*)0x004E7E90 = shake[0];
	*(float*)0x004E7E94 = shake[1];
}

static LayerTargetState th15_active_layer_state;

static void th15_clear_frame_runtime() {
	for (size_t i = 0; i < th15_dynamic_groups.size(); ++i)
		ReleaseSavedState(th15_dynamic_groups[i].device_state);
	if (th15_active_layer_state.target != nullptr) {
		IDirect3DDevice9* device = d3d9_hooked_device();
		if (device != nullptr) {
			device->SetRenderTarget(0, th15_active_layer_state.target);
			device->SetDepthStencilSurface(th15_active_layer_state.depth);
			device->SetViewport(&th15_active_layer_state.viewport);
			device->SetScissorRect(&th15_active_layer_state.scissor);
			device->SetRenderState(D3DRS_SCISSORTESTENABLE,
				th15_active_layer_state.scissor_test);
		}
		th15_active_layer_state.target->Release();
	}
	if (th15_active_layer_state.depth != nullptr)
		th15_active_layer_state.depth->Release();
	th15_active_layer_state = {};
	for (size_t i = 0; i < th15_target_count && i < th15_target_pool.size(); ++i) {
		if (th15_target_pool[i].target != nullptr)
			th15_target_pool[i].target->Release();
		if (th15_target_pool[i].depth != nullptr)
			th15_target_pool[i].depth->Release();
		th15_target_pool[i].target = nullptr;
		th15_target_pool[i].depth = nullptr;
	}
	th15_render_ops.clear();
	th15_dynamic_ops.clear();
	th15_dynamic_groups.clear();
	th15_layer_count = 0;
	for (size_t i = 0; i < th15_replay_batch_count; ++i)
		ReleaseSavedState(th15_batch_pool[i].state);
	th15_replay_batch_count = 0;
	th15_target_count = 0;
	th15_active_layer = 0;
	th15_current_dynamic_group = 0;
	th15_current_task_dynamic = false;
	th15_current_draw_group = Th15DrawGroupNone;
	th15_layer_active = false;
	th15_dynamic_group_active = false;
	th15_extra_replaying = false;
	th15_first_dynamic = false;
	th15_frame_failed = false;
	th15_composition_depth = 0;
	th15_render_cache_ready = false;
	th15_extra_draw_failed = false;
	th15_overlay_mask_capture = false;
	th15_dynamic_vms.clear();
}

// Reset must release default-pool surfaces and any references to them held by saved
// state. A change of back-buffer dimensions also invalidates the cached layer sizes.
static void th15_release_render_resources() {
	th15_capture_active = false;
	th15_extra_replaying = false;
	th15_clear_frame_runtime();
	for (size_t i = 0; i < th15_layer_pool.size(); ++i)
		ReleaseTexture(th15_layer_pool[i].texture);
	for (size_t i = 0; i < th15_target_pool.size(); ++i) {
		ReleaseTexture(th15_target_pool[i].image);
		if (th15_target_pool[i].target != nullptr)
			th15_target_pool[i].target->Release();
		if (th15_target_pool[i].depth != nullptr)
			th15_target_pool[i].depth->Release();
	}
	th15_layer_pool.clear();
	th15_target_pool.clear();
	th15_batch_pool.clear();
	ReleaseTexture(th15_full_frame);
	th15_cache_width = 0;
	th15_cache_height = 0;
}

static void th15_add_render_op(unsigned int type, unsigned int index) {
	Th15RenderOp op = {};
	op.type = type;
	op.index = index;
	th15_render_ops.push_back(op);
}

static bool th15_begin_static_layer(IDirect3DDevice9* device, BlendMode mode,
	const BlendSnapshot* effect_blend) {
	IDirect3DSurface9* target = nullptr;
	if (FAILED(device->GetRenderTarget(0, &target)) || target == nullptr)
		return false;
	D3DSURFACE_DESC desc = {};
	const HRESULT desc_result = target->GetDesc(&desc);
	target->Release();
	if (FAILED(desc_result))
		return false;

	if (th15_layer_count >= th15_layer_pool.size())
		th15_layer_pool.push_back({});
	LayerState& layer = th15_layer_pool[th15_layer_count];
	if (!EnsureTexture(device, desc.Width, desc.Height, D3DFMT_A8R8G8B8,
		layer.texture)) {
		return false;
	}
	if (th15_active_layer_state.target != nullptr)
		th15_active_layer_state.target->Release();
	if (th15_active_layer_state.depth != nullptr)
		th15_active_layer_state.depth->Release();
	th15_active_layer_state = {};
	if (FAILED(device->GetRenderTarget(0, &th15_active_layer_state.target)) ||
		th15_active_layer_state.target == nullptr) {
		th15_frame_failed = true;
		return false;
	}
	const HRESULT depth_result = device->GetDepthStencilSurface(
		&th15_active_layer_state.depth);
	if (depth_result == D3DERR_NOTFOUND)
		th15_active_layer_state.depth = nullptr;
	bool saved = SUCCEEDED(depth_result) || depth_result == D3DERR_NOTFOUND;
	saved = SUCCEEDED(device->GetViewport(
		&th15_active_layer_state.viewport)) && saved;
	saved = SUCCEEDED(device->GetScissorRect(
		&th15_active_layer_state.scissor)) && saved;
	saved = SUCCEEDED(device->GetRenderState(D3DRS_SCISSORTESTENABLE,
		&th15_active_layer_state.scissor_test)) && saved;
	if (!saved) {
		th15_active_layer_state.target->Release();
		if (th15_active_layer_state.depth != nullptr)
			th15_active_layer_state.depth->Release();
		th15_active_layer_state = {};
		th15_frame_failed = true;
		return false;
	}

	RECT scissor = { 0, 0, (LONG)desc.Width, (LONG)desc.Height };
	D3DVIEWPORT9 viewport = { 0, 0, desc.Width, desc.Height, 0.0f, 1.0f };
	if (FAILED(device->SetRenderTarget(0, layer.texture.surface)) ||
		FAILED(device->SetDepthStencilSurface(th15_active_layer_state.depth))) {
		device->SetRenderTarget(0, th15_active_layer_state.target);
		device->SetDepthStencilSurface(th15_active_layer_state.depth);
		device->SetViewport(&th15_active_layer_state.viewport);
		device->SetScissorRect(&th15_active_layer_state.scissor);
		device->SetRenderState(D3DRS_SCISSORTESTENABLE,
			th15_active_layer_state.scissor_test);
		th15_active_layer_state.target->Release();
		if (th15_active_layer_state.depth != nullptr)
			th15_active_layer_state.depth->Release();
		th15_active_layer_state = {};
		th15_frame_failed = true;
		return false;
	}
	bool cleared = SUCCEEDED(device->SetViewport(&viewport)) &&
		SUCCEEDED(device->SetScissorRect(&scissor)) &&
		SUCCEEDED(device->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE)) &&
		SUCCEEDED(device->Clear(0, nullptr, D3DCLEAR_TARGET,
			D3DCOLOR_ARGB(0, 0, 0, 0), 1.0f, 0));
	cleared = SUCCEEDED(device->SetViewport(
		&th15_active_layer_state.viewport)) && cleared;
	cleared = SUCCEEDED(device->SetScissorRect(
		&th15_active_layer_state.scissor)) && cleared;
	cleared = SUCCEEDED(device->SetRenderState(D3DRS_SCISSORTESTENABLE,
		th15_active_layer_state.scissor_test)) && cleared;
	if (!cleared) {
		device->SetRenderTarget(0, th15_active_layer_state.target);
		device->SetDepthStencilSurface(th15_active_layer_state.depth);
		device->SetViewport(&th15_active_layer_state.viewport);
		device->SetScissorRect(&th15_active_layer_state.scissor);
		device->SetRenderState(D3DRS_SCISSORTESTENABLE,
			th15_active_layer_state.scissor_test);
		th15_active_layer_state.target->Release();
		if (th15_active_layer_state.depth != nullptr)
			th15_active_layer_state.depth->Release();
		th15_active_layer_state = {};
		th15_frame_failed = true;
		return false;
	}
	layer.blend = mode;
	layer.effect = effect_blend != nullptr;
	if (effect_blend != nullptr)
		layer.effect_blend = *effect_blend;
	th15_active_layer = (unsigned int)th15_layer_count++;
	th15_layer_active = true;
	return true;
}

static void th15_finish_static_layer(IDirect3DDevice9* device) {
	if (!th15_layer_active)
		return;
	LayerState& layer = th15_layer_pool[th15_active_layer];

	D3DVIEWPORT9 end_viewport = {};
	RECT end_scissor = {};
	DWORD end_scissor_test = FALSE;
	IDirect3DSurface9* end_depth = nullptr;
	device->GetViewport(&end_viewport);
	device->GetScissorRect(&end_scissor);
	device->GetRenderState(D3DRS_SCISSORTESTENABLE, &end_scissor_test);
	const HRESULT depth_result = device->GetDepthStencilSurface(&end_depth);
	if (depth_result == D3DERR_NOTFOUND)
		end_depth = nullptr;
	bool restored = SUCCEEDED(depth_result) || depth_result == D3DERR_NOTFOUND;
	restored = SUCCEEDED(device->SetRenderTarget(
		0, th15_active_layer_state.target)) && restored;
	restored = SUCCEEDED(device->SetDepthStencilSurface(end_depth)) && restored;
	restored = SUCCEEDED(device->SetViewport(&end_viewport)) && restored;
	restored = SUCCEEDED(device->SetScissorRect(&end_scissor)) && restored;
	restored = SUCCEEDED(device->SetRenderState(
		D3DRS_SCISSORTESTENABLE, end_scissor_test)) && restored;
	if (!restored) {
		th15_frame_failed = true;
	}
	if (end_depth != nullptr)
		end_depth->Release();
	th15_active_layer_state.target->Release();
	if (th15_active_layer_state.depth != nullptr)
		th15_active_layer_state.depth->Release();
	th15_active_layer_state = {};
	if (!CompositeTexture(device, layer.texture.texture, layer.texture.width,
		layer.texture.height, (BlendMode)layer.blend,
		layer.effect ? &layer.effect_blend : nullptr)) {
		th15_frame_failed = true;
	}
	th15_add_render_op(layer.effect ? Th15OpEffectLayer : Th15OpStaticLayer,
		th15_active_layer);
	th15_layer_active = false;
}

static UINT th15_vertex_count(D3DPRIMITIVETYPE type, UINT primitives) {
	switch (type) {
	case D3DPT_POINTLIST:
		return primitives;
	case D3DPT_LINELIST:
		return primitives * 2;
	case D3DPT_LINESTRIP:
		return primitives == 0 ? 0 : primitives + 1;
	case D3DPT_TRIANGLELIST:
		return primitives * 3;
	case D3DPT_TRIANGLESTRIP:
	case D3DPT_TRIANGLEFAN:
		return primitives == 0 ? 0 : primitives + 2;
	default:
		return 0;
	}
}

// A menu can replace the scene camera or shrink the viewport before Present. Save
// the transforms and clipping at the draw that used them. DrawPrimitiveUP also needs
// a copy of its transient vertices, while DrawPrimitive uses the bound vertex buffer.
static void th15_record_replay_batch(IDirect3DDevice9* device,
	const Primitive& primitive, const void* vertices) {
	if (!primitive.vertex_buffer && vertices == nullptr)
		return;
	if (th15_replay_batch_count >= th15_batch_pool.size())
		th15_batch_pool.push_back({});
	Th15ReplayBatch& batch = th15_batch_pool[th15_replay_batch_count];
	if (!primitive.vertex_buffer) {
		const UINT vertex_count = th15_vertex_count(
			primitive.type, primitive.primitive_count);
		const size_t byte_count = (size_t)vertex_count * primitive.stride;
		if (byte_count == 0) {
			th15_frame_failed = true;
			return;
		}
		batch.vertices.resize(byte_count);
		memcpy(batch.vertices.data(), vertices, byte_count);
	}
	if (!SaveDeviceState(device, batch.state)) {
		th15_frame_failed = true;
		return;
	}
	batch.primitive = primitive;
	th15_add_render_op(Th15OpCompositionBatch,
		(unsigned int)th15_replay_batch_count);
	++th15_replay_batch_count;
}

static bool th15_draw_replay_batch(IDirect3DDevice9* device, unsigned int index) {
	if (index >= th15_replay_batch_count)
		return false;
	Th15ReplayBatch& batch = th15_batch_pool[index];
	if (!ApplyDeviceState(device, batch.state))
		return false;
	const void* vertices =
		batch.primitive.vertex_buffer ? nullptr : batch.vertices.data();
	return SUCCEEDED(SubmitPrimitive(device, batch.primitive, vertices));
}

static bool th15_dynamic_vm(void* vm) {
	return std::binary_search(th15_dynamic_vms.begin(), th15_dynamic_vms.end(), vm);
}

static void th15_flush_sprite_queue() {
	void* manager = *(void**)th15_sprite_manager;
	if (manager != nullptr)
		th15_draw_sprite_queue(manager);
}

static bool th15_capture_target_base() {
	IDirect3DDevice9* device = d3d9_hooked_device();
	IDirect3DSurface9* target = nullptr;
	if (device == nullptr || FAILED(device->GetRenderTarget(0, &target)) ||
		target == nullptr) {
		return false;
	}
	D3DSURFACE_DESC desc = {};
	if (th15_target_count >= th15_target_pool.size())
		th15_target_pool.push_back({});
	Th15TargetBase& base = th15_target_pool[th15_target_count];
	if (FAILED(target->GetDesc(&desc)) ||
		!EnsureTexture(device, desc.Width, desc.Height, desc.Format,
		base.image) ||
		FAILED(CopySurface(device, target, base.image.surface))) {
		target->Release();
		return false;
	}
	if (base.target != nullptr)
		base.target->Release();
	if (base.depth != nullptr)
		base.depth->Release();
	base.target = target;
	device->GetDepthStencilSurface(&base.depth);
	device->GetViewport(&base.viewport);
	device->GetScissorRect(&base.scissor);
	device->GetRenderState(D3DRS_SCISSORTESTENABLE, &base.scissor_test);
	th15_add_render_op(Th15OpTargetBase, (unsigned int)th15_target_count++);
	return true;
}

static void th15_finish_dynamic_group() {
	if (!th15_dynamic_group_active)
		return;
	th15_add_render_op(Th15OpGroupEnd, th15_current_dynamic_group);
	th15_dynamic_group_active = false;
	++th15_current_dynamic_group;
}

static void th15_close_dynamic_group() {
	if (th15_current_draw_group != Th15DrawGroupDynamic)
		return;
	th15_flush_sprite_queue();
	th15_finish_dynamic_group();
	th15_current_draw_group = th15_first_dynamic
		? Th15DrawGroupStatic
		: Th15DrawGroupNone;
}

static bool th15_begin_dynamic_group() {
	if (th15_dynamic_group_active)
		return true;
	if (th15_dynamic_groups.size() == th15_current_dynamic_group)
		th15_dynamic_groups.push_back({});
	Th15DynamicGroup& group = th15_dynamic_groups[th15_current_dynamic_group];
	if (!SaveDeviceState(d3d9_hooked_device(), group.device_state)) {
		th15_frame_failed = true;
		return false;
	}
	th15_save_anm_state(group.anm_state);
	th15_save_shake(group.shake);
	th15_add_render_op(Th15OpGroupBegin, th15_current_dynamic_group);
	th15_dynamic_group_active = true;
	return true;
}

static void th15_transition_to_static() {
	if (!th15_capture_active || th15_extra_replaying)
		return;
	if (th15_current_draw_group == Th15DrawGroupDynamic)
		th15_close_dynamic_group();
	if (th15_first_dynamic)
		th15_current_draw_group = Th15DrawGroupStatic;
}

static bool th15_prepare_dynamic_draw() {
	// A paused scene has no motion to project. Leave the pause atlas and
	// frozen sprites together in the full-frame copy taken at priority 82.
	if (!th15_capture_active || th15_extra_replaying || th15_composition_depth != 0 ||
		th15_paused() || th15_bullets_held())
		return false;
	if (th15_current_draw_group == Th15DrawGroupStatic) {
		th15_flush_sprite_queue();
		th15_finish_static_layer(d3d9_hooked_device());
		th15_current_draw_group = Th15DrawGroupNone;
	} else if (th15_current_draw_group == Th15DrawGroupNone) {
		th15_flush_sprite_queue();
	}
	if (!th15_first_dynamic) {
		if (!th15_capture_target_base()) {
			th15_frame_failed = true;
			return false;
		}
		th15_first_dynamic = true;
	}
	if (!th15_begin_dynamic_group())
		return false;
	th15_current_draw_group = Th15DrawGroupDynamic;
	return true;
}

static void th15_add_dynamic_op(unsigned int kind, void* first, void* second) {
	if (!th15_prepare_dynamic_draw())
		return;
	Th15DynamicOp op = {};
	op.kind = kind;
	op.first = first;
	op.second = second;
	th15_render_ops.push_back({ Th15OpDynamic,
		(unsigned int)th15_dynamic_ops.size() });
	th15_dynamic_ops.push_back(op);
}

static void th15_begin_recorded_dynamic_task(void* callback, void* object) {
	if (!Config::InterpolatePlayerBody)
		return;
	th15_add_dynamic_op(Th15DynamicTask, callback, object);
	th15_current_task_dynamic = th15_dynamic_group_active;
}

static int th15_call_player_callback(void* callback, void* player) {
	char* object = (char*)player;
	float position[3];
	memcpy(position, object + 0x5FC, sizeof(position));
	const DWORD flag = *(DWORD*)(object + 0x2C);
	const int result = ((int(__thiscall*)(void*))callback)(player);
	memcpy(object + 0x5FC, position, sizeof(position));
	*(DWORD*)(object + 0x2C) = flag;
	return result;
}

// The target switches at priorities 14/24/41/54 precede composition at 15/25/42/55.
// Flush queued sprites before crossing a boundary or they land on the next target.
// Priority 82 closes capture after the original callback has drawn.
static bool th15_render_target_switch(unsigned int priority) {
	return priority == 14 || priority == 24 || priority == 41 || priority == 54;
}

static bool th15_render_composition(unsigned int priority) {
	return priority == 15 || priority == 25 || priority == 42 || priority == 55;
}

static void th15_finish_current_content() {
	th15_close_dynamic_group();
	th15_flush_sprite_queue();
	if (th15_layer_active)
		th15_finish_static_layer(d3d9_hooked_device());
	th15_current_draw_group = Th15DrawGroupNone;
}

static void th15_finish_default_frame();

static int __fastcall th15_task_call_dispatch(void* task_address) {
	char* task = (char*)task_address;
	const unsigned int priority = *(unsigned int*)task;
	void* callback = *(void**)(task + 8);
	void* object = *(void**)(task + 0x24);
	if (callback == nullptr)
		return 0;

	if (!th15_capture_active || th15_extra_replaying)
		return ((int(__thiscall*)(void*))callback)(object);

	if (priority == 82) {
		th15_finish_current_content();
		const int result = ((int(__thiscall*)(void*))callback)(object);
		th15_finish_default_frame();
		return result;
	}

	if (th15_render_target_switch(priority)) {
		th15_finish_current_content();
		const int result = ((int(__thiscall*)(void*))callback)(object);
		if (th15_first_dynamic) {
			if (!th15_capture_target_base())
				th15_frame_failed = true;
			th15_current_draw_group = Th15DrawGroupStatic;
		}
		return result;
	}

	if (th15_render_composition(priority)) {
		th15_finish_current_content();
		const int result = ((int(__thiscall*)(void*))callback)(object);
		if (th15_first_dynamic)
			th15_current_draw_group = Th15DrawGroupStatic;
		return result;
	}

	if (priority == 28 && callback == (void*)0x004559D0) {
		th15_begin_recorded_dynamic_task(callback, object);
		const int result = ((int(__thiscall*)(void*))callback)(object);
		th15_current_task_dynamic = false;
		th15_transition_to_static();
		return result;
	}

	th15_transition_to_static();
	return ((int(__thiscall*)(void*))callback)(object);
}

static __declspec(naked) void th15_task_call_hook() {
	__asm {
		mov edx, ecx
		mov ecx, edi
		jmp th15_task_call_dispatch
	}
}

static void th15_mark_anm_vm(void* manager, void* vm) {
	if (!th15_capture_active || th15_extra_replaying || th15_current_task_dynamic ||
		th15_composition_depth != 0)
		return;
	if (th15_dynamic_vm(vm))
		th15_add_dynamic_op(Th15DynamicAnmVm, manager, vm);
	else
		th15_transition_to_static();
}

static int __fastcall th15_anm_vm_bridge(void* manager, void*, void* vm) {
	th15_mark_anm_vm(manager, vm);
	// Keep the transition mask and its pattern together in one static layer. Flush
	// on both sides of the VM draw so adjacent sprites stay outside the mask.
	if (th15_capture_active && th15_first_dynamic && !th15_extra_replaying &&
		!th15_overlay_mask_capture && th15_composition_depth == 0 &&
		th15_current_draw_group == Th15DrawGroupStatic &&
		*(DWORD*)((char*)vm + 0x5D4) == 1) {
		void* block = *(void**)((char*)vm + 0x5C4);
		const DWORD mode = block != nullptr
			? *(DWORD*)((char*)block + 0x1E28)
			: 0xFFFFFFFFu;
		if (mode == 2 || (mode == 0 && *(DWORD*)0x004E78CC == 21)) {
			IDirect3DDevice9* device = d3d9_hooked_device();
			th15_flush_sprite_queue();
			th15_finish_static_layer(device);
			const bool started =
				th15_begin_static_layer(device, BlendOver, nullptr);
			if (!started)
				th15_frame_failed = true;
			th15_overlay_mask_capture = true;
			const int result =
				((int(__thiscall*)(void*, void*))0x004817D0)(manager, vm);
			th15_flush_sprite_queue();
			th15_overlay_mask_capture = false;
			if (started)
				th15_finish_static_layer(device);
			th15_current_draw_group = Th15DrawGroupStatic;
			return result;
		}
	}
	return ((int(__thiscall*)(void*, void*))0x004817D0)(manager, vm);
}

static void th15_mark_enemy_vm(void* manager, void* vm, size_t bullet_offset) {
	if (!th15_capture_active || th15_extra_replaying || th15_current_task_dynamic ||
		th15_composition_depth != 0 ||
		!Config::InterpolateBulletsAndLasers || th15_bullets_held()) {
		if (th15_capture_active && !th15_extra_replaying &&
			!th15_current_task_dynamic && th15_composition_depth == 0)
			th15_transition_to_static();
		return;
	}
	char* bullet = (char*)vm - bullet_offset;
	const float factor = th15_bullet_step_factor(
		*(unsigned short*)(bullet + th15_bullet_state),
		*(unsigned int*)(bullet + th15_bullet_flags));
	if (factor == 0.0f) {
		th15_transition_to_static();
		return;
	}
	th15_add_dynamic_op(bullet_offset == 0x630
		? Th15DynamicEnemyVm630
		: Th15DynamicEnemyVm28, manager, vm);
}

static int __fastcall th15_enemy_vm_630_bridge(void* manager, void*, void* vm) {
	th15_mark_enemy_vm(manager, vm, 0x630);
	return ((int(__thiscall*)(void*, void*))0x004817D0)(manager, vm);
}

static int __fastcall th15_enemy_vm_28_bridge(void* manager, void*, void* vm) {
	th15_mark_enemy_vm(manager, vm, 0x28);
	return ((int(__thiscall*)(void*, void*))0x004817D0)(manager, vm);
}

static void th15_mark_laser(void* laser) {
	if (!th15_capture_active || th15_extra_replaying || th15_current_task_dynamic ||
		th15_composition_depth != 0)
		return;
	if (Config::InterpolateBulletsAndLasers && th15_laser_layout(laser) != nullptr)
		th15_add_dynamic_op(Th15DynamicLaser, laser, nullptr);
	else
		th15_transition_to_static();
}

static int __fastcall th15_laser_draw_bridge(void* laser) {
	if (!th15_extra_replaying) {
		th15_mark_laser(laser);
		return ((int(__thiscall*)(void*))(*(void***)laser)[5])(laser);
	}

	const void* vtable = *(void**)laser;
	const size_t offsets_line[] = { 2348, 3892, 5436 };
	const size_t offsets_infinite[] = { 2384, 3928 };
	const size_t* offsets = nullptr;
	size_t count = 0;
	if (vtable == (const void*)0x004CC964) {
		offsets = offsets_line;
		count = _countof(offsets_line);
	} else if (vtable == (const void*)0x004CC8F8) {
		offsets = offsets_infinite;
		count = _countof(offsets_infinite);
	}

	float positions[5][3] = {};
	for (size_t i = 0; i < count; ++i) {
		memcpy(positions[i], (char*)laser + offsets[i] + 0x38, sizeof(positions[i]));
	}
	DWORD first_flag = 0;
	float first_angle = 0.0f;
	if (count != 0) {
		first_flag = *(DWORD*)((char*)laser + offsets[0] + 0x18);
		first_angle = *(float*)((char*)laser + offsets[0] + 0x4C);
	}

	const int result =
		((int(__thiscall*)(void*))(*(void***)laser)[5])(laser);

	for (size_t i = 0; i < count; ++i) {
		memcpy((char*)laser + offsets[i] + 0x38, positions[i], sizeof(positions[i]));
	}
	if (count != 0) {
		*(DWORD*)((char*)laser + offsets[0] + 0x18) = first_flag;
		*(float*)((char*)laser + offsets[0] + 0x4C) = first_angle;
	}
	return result;
}

static __declspec(naked) void th15_laser_draw_hook() {
	__asm {
		push esi
		mov esi, ecx
		call th15_laser_draw_bridge
		mov ecx, esi
		pop esi
		push 004419B4h
		ret
	}
}

static int __fastcall th15_composition_vm_bridge(void* manager, void*, void* vm) {
	const bool capture = th15_capture_active && !th15_extra_replaying;
	if (capture) {
		th15_finish_current_content();
		th15_flush_sprite_queue();
		++th15_composition_depth;
	}
	const int result = ((int(__thiscall*)(void*, void*))0x004817D0)(manager, vm);
	if (capture) {
		th15_flush_sprite_queue();
		--th15_composition_depth;
		if (th15_first_dynamic)
			th15_current_draw_group = Th15DrawGroupStatic;
	}
	return result;
}

static HRESULT th15_handle_primitive(IDirect3DDevice9* device,
	const Primitive& primitive, const void* vertices) {
	if (th15_extra_replaying) {
		const HRESULT result = SubmitPrimitive(device, primitive, vertices);
		if (FAILED(result))
			th15_extra_draw_failed = true;
		return result;
	}
	if (!th15_capture_active)
		return SubmitPrimitive(device, primitive, vertices);

	if (th15_overlay_mask_capture ||
		(th15_composition_depth == 0 &&
			th15_current_draw_group == Th15DrawGroupDynamic)) {
		const HRESULT result = SubmitPrimitive(device, primitive, vertices);
		if (FAILED(result))
			th15_frame_failed = true;
		return result;
	}

	if (th15_composition_depth != 0) {
		if (th15_first_dynamic)
			th15_record_replay_batch(device, primitive, vertices);
		const HRESULT result = SubmitPrimitive(device, primitive, vertices);
		if (FAILED(result))
			th15_frame_failed = true;
		return result;
	}

	if (th15_current_draw_group != Th15DrawGroupStatic || !th15_first_dynamic)
		return SubmitPrimitive(device, primitive, vertices);

	BlendSnapshot blend = {};
	SaveBlend(device, blend);
	const BlendMode mode = ClassifyBlend(blend);
	// These effects depend on the destination or on a distinct blend equation.
	// Keep their blend state with the layer for composition at its original depth.
	const bool independent = mode == BlendSubtract ||
		mode == BlendDestAlpha || mode == BlendMax ||
		mode == BlendOther;
	if (independent) {
		if (th15_layer_active &&
			(!th15_layer_pool[th15_active_layer].effect ||
				th15_layer_pool[th15_active_layer].blend != (unsigned int)mode ||
				memcmp(&th15_layer_pool[th15_active_layer].effect_blend, &blend,
					sizeof(blend)) != 0)) {
			th15_finish_static_layer(device);
		}
		if (!th15_layer_active && !th15_begin_static_layer(device, mode, &blend)) {
			th15_frame_failed = true;
			return SubmitPrimitive(device, primitive, vertices);
		}
		ApplyEffectBlend(device, mode, blend);
		const HRESULT result = SubmitPrimitive(device, primitive, vertices);
		if (FAILED(result))
			th15_frame_failed = true;
		RestoreBlend(device, blend);
		return result;
	}

	if (th15_layer_active && th15_layer_pool[th15_active_layer].effect)
		th15_finish_static_layer(device);
	if (!th15_layer_active && !th15_begin_static_layer(device, mode, nullptr)) {
		th15_frame_failed = true;
		return SubmitPrimitive(device, primitive, vertices);
	}

	if (mode == BlendCover) {
		const HRESULT result = DrawCover(device, primitive, vertices, blend);
		if (FAILED(result))
			th15_frame_failed = true;
		return result;
	}
	ApplyLayerBlend(device, mode, blend);
	const HRESULT result = SubmitPrimitive(device, primitive, vertices);
	if (FAILED(result))
		th15_frame_failed = true;
	RestoreBlend(device, blend);
	return result;
}

static HRESULT __stdcall th15_draw_primitive_up_hook(IDirect3DDevice9* device,
	D3DPRIMITIVETYPE type, UINT primitives, const void* vertices, UINT stride) {
	const Primitive primitive = { type, primitives, 0, stride, false };
	return th15_handle_primitive(device, primitive, vertices);
}

static HRESULT __stdcall th15_draw_primitive_hook(IDirect3DDevice9* device,
	D3DPRIMITIVETYPE type, UINT start_vertex, UINT primitive_count) {
	const Primitive primitive = { type, primitive_count, start_vertex, 0, true };
	return th15_handle_primitive(device, primitive, nullptr);
}

static bool th15_cache_should_run() {
	return Limiter::PresentRate() > Limiter::game_fps && Limiter::InterpolationAllowed();
}

bool Th15LayerCache::Ready() {
	return th15_render_cache_ready;
}

void Th15LayerCache::Finish() {
	// A cached draw contains game pointers valid only for this original pass.
	// Never let a skipped render reuse them on a later Present.
	th15_render_cache_ready = false;
	th15_capture_active = false;
}

static void th15_begin_capture_frame() {
	IDirect3DDevice9* device = d3d9_hooked_device();
	if (!device || !th15_hooks_ready || !th15_cache_should_run()) {
		if (th15_cache_width || th15_cache_height)
			th15_release_render_resources();
		return;
	}
	IDirect3DSurface9* back_buffer = nullptr;
	D3DSURFACE_DESC desc = {};
	if (SUCCEEDED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back_buffer)) &&
		back_buffer != nullptr) {
		back_buffer->GetDesc(&desc);
		back_buffer->Release();
	}

	if (desc.Width != 0 && desc.Height != 0 &&
		(desc.Width != th15_cache_width || desc.Height != th15_cache_height)) {
		th15_release_render_resources();
		th15_cache_width = desc.Width;
		th15_cache_height = desc.Height;
	} else {
		th15_clear_frame_runtime();
	}

	th15_capture_active = desc.Width != 0 && desc.Height != 0;
}

static bool th15_capture_full_frame() {
	IDirect3DDevice9* device = d3d9_hooked_device();
	IDirect3DSurface9* target = nullptr;
	if (device == nullptr || FAILED(device->GetRenderTarget(0, &target)) ||
		target == nullptr) {
		return false;
	}
	D3DSURFACE_DESC desc = {};
	const bool result = SUCCEEDED(target->GetDesc(&desc)) &&
		EnsureTexture(device, desc.Width, desc.Height, desc.Format,
			th15_full_frame) &&
		SUCCEEDED(CopySurface(device, target, th15_full_frame.surface));
	target->Release();
	return result;
}

static void th15_finish_default_frame() {
	if (!th15_capture_active)
		return;
	th15_finish_current_content();
	// Without dynamic draws the final image alone is sufficient. Once a dynamic
	// object has been drawn, reusing that image would also keep its old position.
	// A failed capture or an unfinished composition invalidates the entire frame.
	bool ready = !th15_frame_failed && th15_composition_depth == 0;
	if (!th15_first_dynamic)
		ready = ready && th15_capture_full_frame();
	else
		ready = ready && th15_target_count != 0 && !th15_render_ops.empty();
	th15_render_cache_ready = ready;
	th15_capture_active = false;
}

static void th15_replay_dynamic_op(const Th15DynamicOp& op) {
	switch (op.kind) {
	case Th15DynamicTask:
		th15_call_player_callback(op.first, op.second);
		break;
	case Th15DynamicAnmVm:
		((int(__thiscall*)(void*, void*))0x004817D0)(op.first, op.second);
		break;
	case Th15DynamicEnemyVm630:
	case Th15DynamicEnemyVm28: {
		char* vm = (char*)op.second;
		const size_t offset = op.kind == Th15DynamicEnemyVm630 ? 0x630 : 0x28;
		char* bullet = vm - offset;
		float saved[3];
		const float* position = (const float*)(bullet + th15_bullet_position);
		float* vm_position = (float*)(vm + (op.kind == Th15DynamicEnemyVm630
			? 0x38
			: th15_object_position));
		for (int axis = 0; axis < 3; ++axis) {
			saved[axis] = vm_position[axis];
			vm_position[axis] = position[axis];
		}
		((int(__thiscall*)(void*, void*))0x004817D0)(op.first, op.second);
		for (int axis = 0; axis < 3; ++axis)
			vm_position[axis] = saved[axis];
		break;
	}
	case Th15DynamicLaser:
		th15_laser_draw_bridge(op.first);
		break;
	}
}

// Static content can cover a moving object or feed a later composition pass.
// Preserve the original interleaving, including the target contents that preceded
// each group. Drawing all moving objects last would put them above foreground UI.
static bool th15_replay_ordered(IDirect3DDevice9* device) {
	for (size_t i = 0; i < th15_render_ops.size(); ++i) {
		const Th15RenderOp& op = th15_render_ops[i];
		if (op.type == Th15OpTargetBase) {
			if (op.index >= th15_target_count)
				return false;
			Th15TargetBase& base = th15_target_pool[op.index];
			if (base.target == nullptr ||
				FAILED(device->SetTexture(0, nullptr)) ||
				FAILED(device->SetRenderTarget(0, base.target)) ||
				FAILED(device->SetDepthStencilSurface(base.depth))) {
				return false;
			}
			device->SetViewport(&base.viewport);
			device->SetScissorRect(&base.scissor);
			device->SetRenderState(D3DRS_SCISSORTESTENABLE, base.scissor_test);
			if (FAILED(CopySurface(device, base.image.surface, base.target)))
				return false;
		} else if (op.type == Th15OpGroupBegin) {
			if (op.index >= th15_dynamic_groups.size())
				return false;
			Th15DynamicGroup& group = th15_dynamic_groups[op.index];
			if (!ApplyDeviceState(device, group.device_state))
				return false;
			th15_restore_anm_state(group.anm_state);
			th15_restore_shake(group.shake);
		} else if (op.type == Th15OpDynamic) {
			if (op.index >= th15_dynamic_ops.size())
				return false;
			th15_replay_dynamic_op(th15_dynamic_ops[op.index]);
		} else if (op.type == Th15OpGroupEnd) {
			th15_flush_sprite_queue();
		} else if (op.type == Th15OpStaticLayer || op.type == Th15OpEffectLayer) {
			if (op.index >= th15_layer_count)
				return false;
			LayerState& layer = th15_layer_pool[op.index];
			if (!CompositeTexture(device, layer.texture.texture,
				layer.texture.width, layer.texture.height,
				(BlendMode)layer.blend,
				op.type == Th15OpEffectLayer ? &layer.effect_blend : nullptr)) {
				return false;
			}
		} else if (op.type == Th15OpCompositionBatch) {
			if (!th15_draw_replay_batch(device, op.index))
				return false;
		}
	}
	return true;
}

void Th15LayerCache::Render() {
	th15_begin_capture_frame();
	// Sample the player, options and shots after the update and before recording
	// their draws. Extra presentations must never feed projected positions back
	// into the next motion sample.
	th15_player_measure(th15_capture_active ? &th15_dynamic_vms : nullptr);
	if (th15_capture_active) {
		std::sort(th15_dynamic_vms.begin(), th15_dynamic_vms.end());
		th15_dynamic_vms.erase(std::unique(th15_dynamic_vms.begin(), th15_dynamic_vms.end()),
			th15_dynamic_vms.end());
	}
	// The tool's frame is built by now (it runs from the scene update's return, before this) but
	// not drawn yet (that happens on the return of the render below): the point to watch it from
	ToolState::WatchFrameReady(th15_tool_frame_address, th15_tool_draw_address);
	th15_render_objects();
}

// 外推帧只还原默认帧保存的目标层，再调用记录下来的动态对象绘制函数。
// 舞台、背景、文字和界面不会在这里重新遍历，工具叠加层通过原来的返回入口单独重画。
bool Th15LayerCache::Present(float t) {
	IDirect3DDevice9* device = d3d9_hooked_device();
	if (device == nullptr || !th15_render_cache_ready)
		return false;

	SavedDeviceState enter_state = {};
	if (!SaveDeviceState(device, enter_state))
		return false;
	Th15SavedAnmState enter_anm = {};
	float enter_shake[2];
	th15_save_anm_state(enter_anm);
	th15_save_shake(enter_shake);
	if (FAILED(device->BeginScene())) {
		ReleaseSavedState(enter_state);
		return false;
	}

	th15_extra_replaying = true;
	th15_extra_draw_failed = false;
	th15_reset_sprite_queue();
	*(DWORD*)0x004E81E4 = 0xFF;
	th15_prepare_render((void*)0x004E77D0);
	bool ok = true;
	if (th15_first_dynamic) {
		th15_project(t);
		ok = th15_replay_ordered(device) && !th15_extra_draw_failed;
	} else {
		IDirect3DSurface9* back_buffer = nullptr;
		if (SUCCEEDED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO,
			&back_buffer)) && back_buffer != nullptr) {
			ok = SUCCEEDED(device->SetRenderTarget(0, back_buffer)) &&
				SUCCEEDED(device->SetDepthStencilSurface(nullptr)) &&
				SUCCEEDED(CopySurface(device, th15_full_frame.surface,
					back_buffer));
			back_buffer->Release();
		} else {
			ok = false;
		}
	}

	ok = ok && !th15_extra_draw_failed;
	ok = ApplyDeviceState(device, enter_state) && ok;
	ReleaseSavedState(enter_state);
	th15_restore_anm_state(enter_anm);
	th15_restore_shake(enter_shake);
	th15_extra_replaying = false;
	if (ok) {
		ToolState::ReadyToDraw();
		((void(*)())th15_tool_draw_address)();
	}
	// As in the full redraw, let the tool see projected hitboxes. Always undo
	// the motion, even when a failed composition skipped the overlay.
	if (th15_first_dynamic)
		th15_restore_positions();

	device->SetTexture(0, nullptr);
	if (FAILED(device->EndScene()))
		ok = false;

	if (!ok)
		return false;
	// The original Present goes through the tool hooks once per game frame. The
	// overlay has already been redrawn above, so bypass those hooks on extras.
	d3d9_present_bypassing_hooks();
	overlay_mark_presentation();
	return true;
}

static bool th15_patch_known_call(DWORD call_site, DWORD expected_target, void* replacement) {
	const BYTE* call = (const BYTE*)call_site;
	if (call[0] != 0xE8 ||
		call_site + 5 + *(const int*)(call + 1) != expected_target) {
		return false;
	}
	patch_call(call_site, replacement);
	return true;
}

void Th15LayerCache::Install() {
	D3D9Hook::SetDeviceResetCallback(th15_release_render_resources);
	unsigned int patched = 0;
	static const BYTE task_call_expected[] = { 0x8B, 0x47, 0x08, 0xFF, 0xD0 };
	if (memcmp((const void*)0x0040168D, task_call_expected, sizeof(task_call_expected)) == 0) {
		patch_call(0x0040168D, (void*)th15_task_call_hook);
		++patched;
	} else {
		printf("th15 draw task call at 0x40168D doesn't look like the known one, skipping!\n");
	}

	if (th15_patch_known_call(0x00487B9C, 0x004817D0, (void*)th15_anm_vm_bridge))
		++patched;
	else
		printf("th15 ordinary ANM call at 0x487B9C doesn't look like the known one, skipping!\n");
	if (th15_patch_known_call(0x0041A2E5, 0x004817D0, (void*)th15_enemy_vm_630_bridge))
		++patched;
	else
		printf("th15 enemy ANM call at 0x41A2E5 doesn't look like the known one, skipping!\n");
	if (th15_patch_known_call(0x0041A39B, 0x004817D0, (void*)th15_enemy_vm_28_bridge))
		++patched;
	else
		printf("th15 enemy ANM call at 0x41A39B doesn't look like the known one, skipping!\n");

	static const DWORD composition_sites[] = {
		0x0044EB35, 0x0044ECE5, 0x0044EE40, 0x0044EF77,
	};
	for (DWORD address : composition_sites) {
		if (th15_patch_known_call(address, 0x004817D0,
			(void*)th15_composition_vm_bridge)) {
			++patched;
		} else {
			printf("th15 composition call at 0x%x doesn't look like the known one, skipping!\n",
				address);
		}
	}

	static const BYTE laser_draw_expected[] = { 0x8B, 0x01, 0xFF, 0x50, 0x14 };
	if (memcmp((const void*)0x004419AF, laser_draw_expected, sizeof(laser_draw_expected)) == 0) {
		patch_jmp(0x004419AF, (void*)th15_laser_draw_hook);
		++patched;
	} else {
		printf("th15 straight laser draw at 0x4419AF doesn't look like the known one, skipping!\n");
	}

	static const BYTE up_draw_91[] = { 0xFF, 0x91, 0x4C, 0x01, 0x00, 0x00 };
	static const BYTE up_draw_92[] = { 0xFF, 0x92, 0x4C, 0x01, 0x00, 0x00 };
	static const BYTE vertex_buffer_draw_92[] = { 0xFF, 0x92, 0x44, 0x01, 0x00, 0x00 };
	struct AnmPrimitiveSite {
		DWORD address;
		const BYTE (&expected)[6];
		void* hook;
	};
	// Keep both immediate and vertex-buffer draw sites. The health ring, item
	// collection line and boss effects need both paths covered on extra frames.
	static const AnmPrimitiveSite anm_primitive_sites[] = {
		{ 0x0047E499, up_draw_91, (void*)th15_draw_primitive_up_hook },
		{ 0x00481312, up_draw_92, (void*)th15_draw_primitive_up_hook },
		{ 0x004821E7, up_draw_91, (void*)th15_draw_primitive_up_hook },
		{ 0x004824EC, up_draw_91, (void*)th15_draw_primitive_up_hook },
		{ 0x0048282B, up_draw_91, (void*)th15_draw_primitive_up_hook },
		{ 0x00480FBE, up_draw_92, (void*)th15_draw_primitive_up_hook },
		{ 0x004817BA, up_draw_92, (void*)th15_draw_primitive_up_hook },
		{ 0x00482A5D, up_draw_92, (void*)th15_draw_primitive_up_hook },
		{ 0x00480AAA, vertex_buffer_draw_92, (void*)th15_draw_primitive_hook },
	};
	const unsigned int expected_hooks = 5u + _countof(composition_sites) +
		_countof(anm_primitive_sites);
	for (const AnmPrimitiveSite& site : anm_primitive_sites) {
		if (memcmp((const void*)site.address, site.expected,
			sizeof(site.expected)) == 0) {
			patch_call(site.address, site.hook);
			BYTE nop = 0x90;
			patch_bytes(site.address + sizeof(site.expected) - 1, &nop, 1);
			++patched;
		} else {
			printf("th15 sprite queue draw at 0x%x doesn't look like the known one, skipping!\n",
				site.address);
		}
	}

	// A missing site can leave holes in a seemingly valid layer. Only enable
	// capture when all required sites matched. The original draw can still run.
	th15_hooks_ready = patched == expected_hooks;
	printf("Frame interpolation: %u of %u render-cache hook(s) installed\n",
		patched, expected_hooks);
}
