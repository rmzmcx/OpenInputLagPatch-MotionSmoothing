#pragma once

#include <d3d9.h>

namespace D3D9Layers {
	struct RenderTexture {
		IDirect3DTexture9* texture;
		IDirect3DSurface9* surface;
		IDirect3DDevice9* device;
		UINT width;
		UINT height;
		D3DFORMAT format;
	};

	struct SavedDeviceState {
		IDirect3DStateBlock9* block;
		IDirect3DBaseTexture9* texture;
		IDirect3DVertexBuffer9* stream;
		UINT offset;
		UINT stride;
		DWORD fvf;
		IDirect3DSurface9* target;
		IDirect3DSurface9* depth;
		D3DVIEWPORT9 viewport;
		RECT scissor;
		DWORD scissor_test;
		D3DMATRIX world;
		D3DMATRIX view;
		D3DMATRIX projection;
	};

	struct LayerTargetState {
		IDirect3DSurface9* target;
		IDirect3DSurface9* depth;
		D3DVIEWPORT9 viewport;
		RECT scissor;
		DWORD scissor_test;
	};

	struct BlendSnapshot {
		DWORD enabled;
		DWORD color_write;
		DWORD source;
		DWORD destination;
		DWORD operation;
		DWORD separate_alpha;
		DWORD source_alpha;
		DWORD destination_alpha;
		DWORD operation_alpha;
	};

	struct LayerState {
		RenderTexture texture;
		unsigned int blend;
		bool effect;
		BlendSnapshot effect_blend;
	};

	enum BlendMode {
		BlendOver,
		BlendAdd,
		BlendCover,
		BlendSubtract,
		BlendDestAlpha,
		BlendMax,
		BlendOther,
	};

	struct Primitive {
		D3DPRIMITIVETYPE type;
		UINT primitive_count;
		UINT start_vertex;
		UINT stride;
		bool vertex_buffer;
	};

	void ReleaseTexture(RenderTexture& texture);
	bool EnsureTexture(IDirect3DDevice9* device, UINT width, UINT height,
		D3DFORMAT format, RenderTexture& texture);
	void ReleaseSavedState(SavedDeviceState& state);
	bool SaveDeviceState(IDirect3DDevice9* device, SavedDeviceState& state);
	bool ApplyDeviceState(IDirect3DDevice9* device,
		const SavedDeviceState& state);
	void SaveBlend(IDirect3DDevice9* device, BlendSnapshot& blend);
	void RestoreBlend(IDirect3DDevice9* device, const BlendSnapshot& blend);
	BlendMode ClassifyBlend(const BlendSnapshot& blend);
	void ApplyLayerBlend(IDirect3DDevice9* device, BlendMode mode,
		const BlendSnapshot& original);
	HRESULT SubmitPrimitive(IDirect3DDevice9* device,
		const Primitive& primitive, const void* vertices);
	HRESULT DrawCover(IDirect3DDevice9* device,
		const Primitive& primitive, const void* vertices,
		const BlendSnapshot& blend);
	void ApplyEffectBlend(IDirect3DDevice9* device, BlendMode mode,
		const BlendSnapshot& original);
	HRESULT CopySurface(IDirect3DDevice9* device,
		IDirect3DSurface9* source, IDirect3DSurface9* destination);
	bool CompositeTexture(IDirect3DDevice9* device,
		IDirect3DTexture9* texture, UINT width, UINT height, BlendMode mode,
		const BlendSnapshot* effect_blend);
}
