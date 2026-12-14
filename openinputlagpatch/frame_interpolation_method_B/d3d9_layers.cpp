#include "d3d9_layers.h"

namespace D3D9Layers {
	struct CopyVertex {
		float x;
		float y;
		float z;
		float rhw;
		float u;
		float v;
	};

	static_assert(sizeof(CopyVertex) == 24, "CopyVertex must be XYZRHW + TEX1");

	void ReleaseTexture(RenderTexture& texture) {
		if (texture.surface != nullptr)
			texture.surface->Release();
		if (texture.texture != nullptr)
			texture.texture->Release();
		texture = {};
	}

	bool EnsureTexture(IDirect3DDevice9* device, UINT width, UINT height,
		D3DFORMAT format, RenderTexture& texture) {
		if (device == nullptr || width == 0 || height == 0)
			return false;
		if (texture.device == device && texture.texture != nullptr && texture.surface != nullptr &&
			texture.width == width && texture.height == height && texture.format == format) {
			return true;
		}

		ReleaseTexture(texture);
		if (FAILED(device->CreateTexture(width, height, 1, D3DUSAGE_RENDERTARGET, format,
			D3DPOOL_DEFAULT, &texture.texture, nullptr))) {
			texture.texture = nullptr;
			return false;
		}
		if (FAILED(texture.texture->GetSurfaceLevel(0, &texture.surface))) {
			texture.texture->Release();
			texture.texture = nullptr;
			return false;
		}
		texture.device = device;
		texture.width = width;
		texture.height = height;
		texture.format = format;
		return true;
	}

	void ReleaseSavedState(SavedDeviceState& state) {
		if (state.block)
			state.block->Release();
		if (state.texture)
			state.texture->Release();
		if (state.stream)
			state.stream->Release();
		if (state.target != nullptr)
			state.target->Release();
		if (state.depth != nullptr)
			state.depth->Release();
		state = {};
	}

	bool SaveDeviceState(IDirect3DDevice9* device, SavedDeviceState& state) {
		ReleaseSavedState(state);
		// Each draw owns its snapshot. Reusing a block across different sprite
		// atlases relies on Capture replacing every binding in the D3D9 wrapper.
		if (!device || FAILED(device->CreateStateBlock(D3DSBT_ALL, &state.block)) ||
			FAILED(device->GetTexture(0, &state.texture)) ||
			FAILED(device->GetStreamSource(0, &state.stream, &state.offset, &state.stride)) ||
			FAILED(device->GetFVF(&state.fvf)) ||
			FAILED(device->GetRenderTarget(0, &state.target))) {
			ReleaseSavedState(state);
			return false;
		}
		device->GetDepthStencilSurface(&state.depth);
		device->GetViewport(&state.viewport);
		device->GetScissorRect(&state.scissor);
		device->GetRenderState(D3DRS_SCISSORTESTENABLE, &state.scissor_test);
		device->GetTransform(D3DTS_WORLD, &state.world);
		device->GetTransform(D3DTS_VIEW, &state.view);
		device->GetTransform(D3DTS_PROJECTION, &state.projection);
		return true;
	}

	bool ApplyDeviceState(IDirect3DDevice9* device,
		const SavedDeviceState& state) {
		// A composition input can still be bound as the previous output.
		// Switch targets before rebinding the atlas and the game's vertex layout.
		return SUCCEEDED(device->SetTexture(0, nullptr)) &&
			SUCCEEDED(device->SetRenderTarget(0, state.target)) &&
			SUCCEEDED(device->SetDepthStencilSurface(state.depth)) &&
			SUCCEEDED(state.block->Apply()) &&
			SUCCEEDED(device->SetTexture(0, state.texture)) &&
			(!state.fvf || SUCCEEDED(device->SetFVF(state.fvf))) &&
			SUCCEEDED(device->SetStreamSource(0, state.stream, state.offset, state.stride)) &&
			SUCCEEDED(device->SetViewport(&state.viewport)) &&
			SUCCEEDED(device->SetScissorRect(&state.scissor)) &&
			SUCCEEDED(device->SetRenderState(D3DRS_SCISSORTESTENABLE, state.scissor_test)) &&
			SUCCEEDED(device->SetTransform(D3DTS_WORLD, &state.world)) &&
			SUCCEEDED(device->SetTransform(D3DTS_VIEW, &state.view)) &&
			SUCCEEDED(device->SetTransform(D3DTS_PROJECTION, &state.projection));
	}

	void SaveBlend(IDirect3DDevice9* device, BlendSnapshot& blend) {
		device->GetRenderState(D3DRS_ALPHABLENDENABLE, &blend.enabled);
		device->GetRenderState(D3DRS_COLORWRITEENABLE, &blend.color_write);
		device->GetRenderState(D3DRS_SRCBLEND, &blend.source);
		device->GetRenderState(D3DRS_DESTBLEND, &blend.destination);
		device->GetRenderState(D3DRS_BLENDOP, &blend.operation);
		device->GetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, &blend.separate_alpha);
		device->GetRenderState(D3DRS_SRCBLENDALPHA, &blend.source_alpha);
		device->GetRenderState(D3DRS_DESTBLENDALPHA, &blend.destination_alpha);
		device->GetRenderState(D3DRS_BLENDOPALPHA, &blend.operation_alpha);
	}

	void RestoreBlend(IDirect3DDevice9* device, const BlendSnapshot& blend) {
		device->SetRenderState(D3DRS_ALPHABLENDENABLE, blend.enabled);
		device->SetRenderState(D3DRS_COLORWRITEENABLE, blend.color_write);
		device->SetRenderState(D3DRS_SRCBLEND, blend.source);
		device->SetRenderState(D3DRS_DESTBLEND, blend.destination);
		device->SetRenderState(D3DRS_BLENDOP, blend.operation);
		device->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, blend.separate_alpha);
		device->SetRenderState(D3DRS_SRCBLENDALPHA, blend.source_alpha);
		device->SetRenderState(D3DRS_DESTBLENDALPHA, blend.destination_alpha);
		device->SetRenderState(D3DRS_BLENDOPALPHA, blend.operation_alpha);
	}

	BlendMode ClassifyBlend(const BlendSnapshot& blend) {
		if (blend.operation == D3DBLENDOP_MAX)
			return BlendMax;
		if (blend.operation == D3DBLENDOP_REVSUBTRACT &&
			blend.source == D3DBLEND_SRCALPHA && blend.destination == D3DBLEND_ONE)
			return BlendSubtract;
		if (blend.operation == D3DBLENDOP_ADD &&
			blend.source == D3DBLEND_DESTALPHA &&
			blend.destination == D3DBLEND_INVDESTALPHA)
			return BlendDestAlpha;
		if (blend.enabled == FALSE ||
			(blend.source == D3DBLEND_ONE && blend.destination == D3DBLEND_ZERO &&
				blend.operation == D3DBLENDOP_ADD) ||
			(blend.source == D3DBLEND_INVDESTCOLOR &&
				blend.destination == D3DBLEND_SRCCOLOR &&
				blend.operation == D3DBLENDOP_ADD))
			return BlendCover;
		if (blend.operation == D3DBLENDOP_ADD &&
			blend.source == D3DBLEND_SRCALPHA && blend.destination == D3DBLEND_INVSRCALPHA) {
			return BlendOver;
		}
		if (blend.operation == D3DBLENDOP_ADD && blend.destination == D3DBLEND_ONE &&
			(blend.source == D3DBLEND_SRCALPHA || blend.source == D3DBLEND_ONE)) {
			return BlendAdd;
		}
		return BlendOther;
	}

	void ApplyLayerBlend(IDirect3DDevice9* device, BlendMode mode,
		const BlendSnapshot& original) {
		device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
		device->SetRenderState(D3DRS_COLORWRITEENABLE,
			D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN |
			D3DCOLORWRITEENABLE_BLUE | D3DCOLORWRITEENABLE_ALPHA);
		device->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
		device->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, TRUE);

		if (mode == BlendOver) {
			device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
			device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
			device->SetRenderState(D3DRS_SRCBLENDALPHA, D3DBLEND_ONE);
			device->SetRenderState(D3DRS_DESTBLENDALPHA, D3DBLEND_INVSRCALPHA);
			device->SetRenderState(D3DRS_BLENDOPALPHA, D3DBLENDOP_ADD);
		} else if (mode == BlendAdd) {
			device->SetRenderState(D3DRS_SRCBLEND, original.source);
			device->SetRenderState(D3DRS_DESTBLEND, original.destination);
			device->SetRenderState(D3DRS_SRCBLENDALPHA, D3DBLEND_ZERO);
			device->SetRenderState(D3DRS_DESTBLENDALPHA, D3DBLEND_ONE);
			device->SetRenderState(D3DRS_BLENDOPALPHA, D3DBLENDOP_ADD);
		} else if (mode == BlendCover) {
			device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
			device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ZERO);
			device->SetRenderState(D3DRS_SRCBLENDALPHA, D3DBLEND_ONE);
			device->SetRenderState(D3DRS_DESTBLENDALPHA, D3DBLEND_ZERO);
			device->SetRenderState(D3DRS_BLENDOPALPHA, D3DBLENDOP_ADD);
		} else {
			RestoreBlend(device, original);
		}
	}

	HRESULT SubmitPrimitive(IDirect3DDevice9* device,
		const Primitive& primitive, const void* vertices) {
		if (primitive.vertex_buffer) {
			return device->DrawPrimitive(primitive.type, primitive.start_vertex,
				primitive.primitive_count);
		}
		return device->DrawPrimitiveUP(primitive.type, primitive.primitive_count,
			vertices, primitive.stride);
	}

	struct AlphaStageSnapshot {
		DWORD operation;
		DWORD argument1;
		DWORD argument2;
		D3DCOLOR texture_factor;
	};

	HRESULT DrawCover(IDirect3DDevice9* device,
		const Primitive& primitive, const void* vertices,
		const BlendSnapshot& blend) {
		AlphaStageSnapshot stage = {};
		device->GetTextureStageState(0, D3DTSS_ALPHAOP, &stage.operation);
		device->GetTextureStageState(0, D3DTSS_ALPHAARG1, &stage.argument1);
		device->GetTextureStageState(0, D3DTSS_ALPHAARG2, &stage.argument2);
		device->GetRenderState(D3DRS_TEXTUREFACTOR, &stage.texture_factor);

		ApplyLayerBlend(device, BlendCover, blend);
		device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
		device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TFACTOR);
		device->SetRenderState(D3DRS_TEXTUREFACTOR, D3DCOLOR_ARGB(255, 255, 255, 255));
		const HRESULT result = SubmitPrimitive(device, primitive, vertices);

		device->SetTextureStageState(0, D3DTSS_ALPHAOP, stage.operation);
		device->SetTextureStageState(0, D3DTSS_ALPHAARG1, stage.argument1);
		device->SetTextureStageState(0, D3DTSS_ALPHAARG2, stage.argument2);
		device->SetRenderState(D3DRS_TEXTUREFACTOR, stage.texture_factor);
		RestoreBlend(device, blend);
		return result;
	}

	void ApplyEffectBlend(IDirect3DDevice9* device, BlendMode mode,
		const BlendSnapshot& original) {
		device->SetRenderState(D3DRS_COLORWRITEENABLE,
			D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN |
			D3DCOLORWRITEENABLE_BLUE | D3DCOLORWRITEENABLE_ALPHA);
		device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
		device->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
		device->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, TRUE);
		if (mode == BlendSubtract) {
			device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
			device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);
			device->SetRenderState(D3DRS_SRCBLENDALPHA, D3DBLEND_ZERO);
			device->SetRenderState(D3DRS_DESTBLENDALPHA, D3DBLEND_ONE);
			device->SetRenderState(D3DRS_BLENDOPALPHA, D3DBLENDOP_ADD);
		} else if (mode == BlendDestAlpha) {
			device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
			device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ZERO);
			device->SetRenderState(D3DRS_SRCBLENDALPHA, D3DBLEND_ONE);
			device->SetRenderState(D3DRS_DESTBLENDALPHA, D3DBLEND_ZERO);
			device->SetRenderState(D3DRS_BLENDOPALPHA, D3DBLENDOP_ADD);
		} else if (mode == BlendMax) {
			device->SetRenderState(D3DRS_SRCBLEND, original.source);
			device->SetRenderState(D3DRS_DESTBLEND, original.destination);
			device->SetRenderState(D3DRS_BLENDOP, original.operation);
			device->SetRenderState(D3DRS_SRCBLENDALPHA, D3DBLEND_ONE);
			device->SetRenderState(D3DRS_DESTBLENDALPHA, D3DBLEND_ZERO);
			device->SetRenderState(D3DRS_BLENDOPALPHA, D3DBLENDOP_ADD);
		} else {
			RestoreBlend(device, original);
		}
	}

	HRESULT CopySurface(IDirect3DDevice9* device,
		IDirect3DSurface9* source, IDirect3DSurface9* destination) {
		if (device == nullptr || source == nullptr || destination == nullptr)
			return E_FAIL;
		return device->StretchRect(source, nullptr, destination, nullptr, D3DTEXF_NONE);
	}

	bool CompositeTexture(IDirect3DDevice9* device,
		IDirect3DTexture9* texture, UINT width, UINT height, BlendMode mode,
		const BlendSnapshot* effect_blend) {
		SavedDeviceState state = {};
		if (!SaveDeviceState(device, state))
			return false;

		D3DVIEWPORT9 viewport = { 0, 0, width, height, 0.0f, 1.0f };
		RECT scissor = { 0, 0, (LONG)width, (LONG)height };
		device->SetViewport(&viewport);
		device->SetScissorRect(&scissor);
		device->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
		device->SetRenderState(D3DRS_CLIPPING, FALSE);
		device->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
		device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
		device->SetRenderState(D3DRS_LIGHTING, FALSE);
		device->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
		device->SetRenderState(D3DRS_STENCILENABLE, FALSE);
		device->SetRenderState(D3DRS_FOGENABLE, FALSE);
		device->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
		device->SetRenderState(D3DRS_COLORWRITEENABLE,
			D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN |
			D3DCOLORWRITEENABLE_BLUE | D3DCOLORWRITEENABLE_ALPHA);
		device->SetTexture(0, nullptr);
		device->SetPixelShader(nullptr);
		device->SetVertexShader(nullptr);
		device->SetVertexDeclaration(nullptr);
		device->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);

		for (DWORD stage = 1; stage < 8; ++stage) {
			device->SetTexture(stage, nullptr);
			device->SetTextureStageState(stage, D3DTSS_COLOROP, D3DTOP_DISABLE);
			device->SetTextureStageState(stage, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
		}
		device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
		device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
		device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
		device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
		device->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
		device->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
		device->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
		device->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
		if (effect_blend != nullptr) {
			device->SetRenderState(D3DRS_COLORWRITEENABLE, effect_blend->color_write);
			device->SetRenderState(D3DRS_ALPHABLENDENABLE, effect_blend->enabled);
			device->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE,
				effect_blend->separate_alpha);
			if (mode == BlendSubtract) {
				device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
				device->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, TRUE);
				device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
				device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);
				device->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_REVSUBTRACT);
				device->SetRenderState(D3DRS_SRCBLENDALPHA, D3DBLEND_ZERO);
				device->SetRenderState(D3DRS_DESTBLENDALPHA, D3DBLEND_ONE);
				device->SetRenderState(D3DRS_BLENDOPALPHA, D3DBLENDOP_ADD);
			} else if (mode == BlendDestAlpha) {
				device->SetRenderState(D3DRS_SRCBLEND, effect_blend->source);
				device->SetRenderState(D3DRS_DESTBLEND, effect_blend->destination);
				device->SetRenderState(D3DRS_BLENDOP, effect_blend->operation);
				device->SetRenderState(D3DRS_SRCBLENDALPHA,
					effect_blend->source_alpha);
				device->SetRenderState(D3DRS_DESTBLENDALPHA,
					effect_blend->destination_alpha);
				device->SetRenderState(D3DRS_BLENDOPALPHA,
					effect_blend->operation_alpha);
				device->SetRenderState(D3DRS_ALPHATESTENABLE, TRUE);
				device->SetRenderState(D3DRS_ALPHAFUNC, D3DCMP_GREATER);
				device->SetRenderState(D3DRS_ALPHAREF, 0);
			} else if (mode == BlendMax) {
				device->SetRenderState(D3DRS_SRCBLEND, effect_blend->source);
				device->SetRenderState(D3DRS_DESTBLEND, effect_blend->destination);
				device->SetRenderState(D3DRS_BLENDOP, effect_blend->operation);
				device->SetRenderState(D3DRS_SRCBLENDALPHA,
					effect_blend->source_alpha);
				device->SetRenderState(D3DRS_DESTBLENDALPHA,
					effect_blend->destination_alpha);
				device->SetRenderState(D3DRS_BLENDOPALPHA,
					effect_blend->operation_alpha);
			} else {
				device->SetRenderState(D3DRS_SRCBLEND, effect_blend->source);
				device->SetRenderState(D3DRS_DESTBLEND, effect_blend->destination);
				device->SetRenderState(D3DRS_BLENDOP, effect_blend->operation);
				device->SetRenderState(D3DRS_SRCBLENDALPHA,
					effect_blend->source_alpha);
				device->SetRenderState(D3DRS_DESTBLENDALPHA,
					effect_blend->destination_alpha);
				device->SetRenderState(D3DRS_BLENDOPALPHA,
					effect_blend->operation_alpha);
			}
		} else {
			device->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, TRUE);
			device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
			device->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
			device->SetRenderState(D3DRS_SRCBLENDALPHA, D3DBLEND_ONE);
			device->SetRenderState(D3DRS_DESTBLENDALPHA, D3DBLEND_INVSRCALPHA);
			device->SetRenderState(D3DRS_BLENDOPALPHA, D3DBLENDOP_ADD);
			device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
			device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
		}

		device->SetTexture(0, texture);
		const float width_f = (float)width;
		const float height_f = (float)height;
		const CopyVertex vertices[4] = {
			{ -0.5f, -0.5f, 0.5f, 1.0f, 0.0f, 0.0f },
			{ width_f - 0.5f, -0.5f, 0.5f, 1.0f, 1.0f, 0.0f },
			{ -0.5f, height_f - 0.5f, 0.5f, 1.0f, 0.0f, 1.0f },
			{ width_f - 0.5f, height_f - 0.5f, 0.5f, 1.0f, 1.0f, 1.0f },
		};
		const HRESULT result = device->DrawPrimitiveUP(
			D3DPT_TRIANGLESTRIP, 2, vertices, sizeof(CopyVertex));
		const bool restored = ApplyDeviceState(device, state);
		ReleaseSavedState(state);
		return SUCCEEDED(result) && restored;
	}
}
