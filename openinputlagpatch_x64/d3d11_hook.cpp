#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include "config.h"
#include "d3d11_hook.h"
#include "limiter.h"
#include "imgui_overlay_x64.h"
#include "overlay.h"
#include "patch_util.h"
#include "x64_overlay.h"

bool install_swapchain_vtable_hooks(IDXGISwapChain* swapchain);

namespace {
IDXGISwapChain* hooked_swapchain;
bool present_hook_installed;
bool swapchain_present_hook_installed;
bool logged_swapchain;
bool swapchain_is_flip_discard;
bool swapchain_is_windowed = true;
bool swapchain_allows_tearing;
IDXGISwapChain* capability_swapchain;
IDXGISwapChain1* capability_swapchain1;
volatile LONG shutting_down;
void* original_present;
using ResizeBuffersFunction = HRESULT(STDMETHODCALLTYPE*)(
	IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);
ResizeBuffersFunction original_resize_buffers;
bool resize_buffers_hook_installed;

struct D3D11Diagnostics {
	unsigned long create_attempts;
	unsigned long screen_changes;
	HRESULT last_backbuffer_result = S_OK;
	HRESULT last_resize_result = S_OK;
	UINT last_resize_width;
	UINT last_resize_height;
	UINT last_resize_format;
	UINT last_resize_flags;
	bool last_resize_kept_tearing;
	UINT last_present_width;
	UINT last_present_height;
	UINT last_present_refresh_numerator;
	UINT last_present_refresh_denominator;
	bool last_present_windowed;
	UINT last_created_width;
	UINT last_created_height;
	bool last_created_windowed;
	LONG last_window_width;
	LONG last_window_height;
	UINT last_viewport_width;
	UINT last_viewport_height;
	UINT last_viewport_top_left_x;
	UINT last_viewport_top_left_y;
	int last_screen_change_result;
	int last_screen_change_width;
	int last_screen_change_height;
	int last_screen_change_refresh;
};
D3D11Diagnostics diagnostics;

void remember_swapchain(IDXGISwapChain* swapchain) {
	if (swapchain == hooked_swapchain)
		return;
	if (swapchain != nullptr)
		swapchain->AddRef();
	if (hooked_swapchain != nullptr)
		hooked_swapchain->Release();
	hooked_swapchain = swapchain;
	swapchain_is_windowed = true;
	if (swapchain != nullptr) {
		DXGI_SWAP_CHAIN_DESC desc = {};
		if (SUCCEEDED(swapchain->GetDesc(&desc)))
			swapchain_is_windowed = desc.Windowed != FALSE;
	}
}

void update_swapchain_capabilities(IDXGISwapChain* swapchain) {
	if (swapchain != capability_swapchain) {
		if (capability_swapchain1 != nullptr) {
			capability_swapchain1->Release();
			capability_swapchain1 = nullptr;
		}
		capability_swapchain = swapchain;
		capability_swapchain1 = nullptr;
		if (swapchain != nullptr)
			swapchain->QueryInterface(__uuidof(IDXGISwapChain1),
				(void**)&capability_swapchain1);
	}
	if (capability_swapchain1 == nullptr)
		return;
	// ResizeBuffers can change the flags without changing the swap-chain
	// object, so the description is read every present.
	DXGI_SWAP_CHAIN_DESC1 desc1 = {};
	if (SUCCEEDED(capability_swapchain1->GetDesc1(&desc1))) {
		swapchain_allows_tearing =
			(desc1.Flags & DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING) != 0;
	}
}

HRESULT present_swapchain(IDXGISwapChain* swapchain, UINT flags) {
	update_swapchain_capabilities(swapchain);
	DXGI_SWAP_CHAIN_DESC desc = {};
	if (SUCCEEDED(swapchain->GetDesc(&desc))) {
		if (desc.OutputWindow != nullptr) {
			Limiter::SetDisplayWindow(desc.OutputWindow);
			x64_overlay_attach(desc.OutputWindow);
		}
		RECT client = {};
		if (desc.OutputWindow != nullptr &&
			GetClientRect(desc.OutputWindow, &client)) {
			diagnostics.last_window_width = client.right - client.left;
			diagnostics.last_window_height = client.bottom - client.top;
		}
		swapchain_is_flip_discard =
			desc.SwapEffect == DXGI_SWAP_EFFECT_FLIP_DISCARD;
		swapchain_is_windowed = desc.Windowed != FALSE;
		diagnostics.last_present_width = desc.BufferDesc.Width;
		diagnostics.last_present_height = desc.BufferDesc.Height;
		diagnostics.last_present_refresh_numerator =
			desc.BufferDesc.RefreshRate.Numerator;
		diagnostics.last_present_refresh_denominator =
			desc.BufferDesc.RefreshRate.Denominator;
		diagnostics.last_present_windowed = desc.Windowed != FALSE;
		if (!logged_swapchain) {
			logged_swapchain = true;
			printf("D3D11 swap chain: effect %u, buffers %u, %ux%u\n",
				(unsigned int)desc.SwapEffect, desc.BufferCount,
				desc.BufferDesc.Width, desc.BufferDesc.Height);
		}
	}

	const bool test_present = (flags & DXGI_PRESENT_TEST) != 0;
	if (!test_present) {
		ID3D11Device* device = nullptr;
		ID3D11DeviceContext* context = nullptr;
		if (SUCCEEDED(swapchain->GetDevice(__uuidof(ID3D11Device), (void**)&device))) {
			device->GetImmediateContext(&context);
		}
		if (device != nullptr && context != nullptr && desc.OutputWindow != nullptr) {
			D3D11_VIEWPORT viewport = {};
			UINT viewport_count = 1;
			context->RSGetViewports(&viewport_count, &viewport);
			if (viewport_count != 0) {
				diagnostics.last_viewport_width =
					(UINT)viewport.Width;
				diagnostics.last_viewport_height =
					(UINT)viewport.Height;
				diagnostics.last_viewport_top_left_x =
					(UINT)viewport.TopLeftX;
				diagnostics.last_viewport_top_left_y =
					(UINT)viewport.TopLeftY;
			}
			X64Imgui::Install(desc.OutputWindow, device, context);
		}
		X64Imgui::NewFrame((int)desc.BufferDesc.Width, (int)desc.BufferDesc.Height);
		x64_overlay_draw(swapchain);

		if (context != nullptr) {
			ID3D11RenderTargetView* previous_targets[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
			ID3D11DepthStencilView* previous_depth = nullptr;
			context->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT,
				previous_targets, &previous_depth);

			ID3D11Texture2D* back_buffer = nullptr;
			ID3D11RenderTargetView* imgui_target = nullptr;
			const bool has_back_buffer =
				SUCCEEDED(swapchain->GetBuffer(0, IID_PPV_ARGS(&back_buffer))) &&
				SUCCEEDED(device->CreateRenderTargetView(back_buffer, nullptr,
					&imgui_target));
			if (has_back_buffer)
				context->OMSetRenderTargets(1, &imgui_target, nullptr);

			X64Imgui::Render();

			context->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT,
				previous_targets, previous_depth);
			if (imgui_target != nullptr)
				imgui_target->Release();
			if (back_buffer != nullptr)
				back_buffer->Release();
			for (ID3D11RenderTargetView* target : previous_targets)
				if (target != nullptr)
					target->Release();
			if (previous_depth != nullptr)
				previous_depth->Release();
		}
		if (context != nullptr)
			context->Release();
		if (device != nullptr)
			device->Release();
	}
	UINT present_flags = flags;
	if (swapchain_allows_tearing && !test_present)
		present_flags |= DXGI_PRESENT_ALLOW_TEARING;
	const HRESULT result = swapchain_present_hook_installed &&
			original_present != nullptr
		? ((HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT))
			original_present)(swapchain, 0, present_flags)
		: swapchain->Present(0, present_flags);
	if (SUCCEEDED(result) && !test_present)
		overlay_mark_presentation();
	return result;
}

HRESULT STDMETHODCALLTYPE resize_buffers_hook(
	IDXGISwapChain* swapchain, UINT buffer_count, UINT width, UINT height,
	DXGI_FORMAT format, UINT flags) {
	if (shutting_down || !d3d11_modules_loaded())
		return E_FAIL;
	if (swapchain == nullptr || original_resize_buffers == nullptr)
		return E_POINTER;

	// DxLib resizes a windowed swap chain with Flags = 0. A swap chain
	// created with ALLOW_TEARING must keep that flag through ResizeBuffers;
	// otherwise D3D11 rejects the resize and DxLib leaves BufferTexture2D
	// null after releasing it, which crashes the next StretchRect.
	bool kept_tearing = false;
	IDXGISwapChain1* swapchain1 = nullptr;
	if (SUCCEEDED(swapchain->QueryInterface(
			__uuidof(IDXGISwapChain1), (void**)&swapchain1)) &&
		swapchain1 != nullptr) {
		DXGI_SWAP_CHAIN_DESC1 desc1 = {};
		if (SUCCEEDED(swapchain1->GetDesc1(&desc1)) &&
			(desc1.Flags & DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING) != 0 &&
			(flags & DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING) == 0) {
			flags |= DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;
			kept_tearing = true;
		}
		swapchain1->Release();
	}

	HRESULT result = original_resize_buffers(
		swapchain, buffer_count, width, height, format, flags);
	if (FAILED(result)) {
		// DxLib has already released its own views before this call. Drop
		// the patch's remaining swap-chain/device references and retry once
		// so an outstanding reference cannot leave BufferTexture2D null.
		const bool tracked = swapchain == hooked_swapchain;
		if (tracked)
			d3d11_prepare_swapchain_recreate();
		result = original_resize_buffers(
			swapchain, buffer_count, width, height, format, flags);
		if (tracked && SUCCEEDED(result))
			d3d11_track_swapchain(swapchain);
	}
	diagnostics.last_resize_result = result;
	diagnostics.last_resize_width = width;
	diagnostics.last_resize_height = height;
	diagnostics.last_resize_format = (UINT)format;
	diagnostics.last_resize_flags = flags;
	diagnostics.last_resize_kept_tearing = kept_tearing;
	if (FAILED(result)) {
		printf("D3D11: ResizeBuffers(%ux%u, flags 0x%X) failed 0x%08lX\n",
			width, height, flags, (unsigned long)result);
	}
	return result;
}

HRESULT STDMETHODCALLTYPE present_hook(
	IDXGISwapChain* swapchain, UINT, UINT flags) {
	if (shutting_down || !d3d11_modules_loaded())
		return S_OK;
	if (swapchain == nullptr)
		return E_POINTER;
	remember_swapchain(swapchain);
	install_swapchain_vtable_hooks(swapchain);
	return present_swapchain(swapchain, flags);
}

}

bool d3d11_install_present_hook(uintptr_t game_present_call) {
	if (present_hook_installed)
		return true;
	if (game_present_call == 0)
		return false;
	patch_call((void*)game_present_call, (void*)&present_hook);
	present_hook_installed = true;
	printf("D3D11: IDXGISwapChain::Present call hook installed at %p\n",
		(void*)game_present_call);
	return true;
}

bool install_swapchain_vtable_hooks(IDXGISwapChain* swapchain) {
	if (swapchain == nullptr)
		return false;

	void** vtable = *(void***)swapchain;
	if (vtable == nullptr)
		return false;
	if (vtable[8] == nullptr)
		return false;
	remember_swapchain(swapchain);
	if (vtable[8] != (void*)&present_hook) {
		DWORD protection = 0;
		if (!VirtualProtect(&vtable[8], sizeof(void*), PAGE_READWRITE,
				&protection))
			return false;
		if (original_present == nullptr)
			original_present = vtable[8];
		vtable[8] = (void*)&present_hook;
		swapchain_present_hook_installed = true;
		DWORD ignored = 0;
		VirtualProtect(&vtable[8], sizeof(void*), protection, &ignored);
		printf("D3D11: swap-chain present hook installed at %p\n",
			(void*)vtable);
	}
	if (vtable[13] != nullptr && vtable[13] != (void*)&resize_buffers_hook) {
		DWORD protection = 0;
		if (VirtualProtect(&vtable[13], sizeof(void*), PAGE_READWRITE,
				&protection)) {
			if (original_resize_buffers == nullptr)
				original_resize_buffers =
					(ResizeBuffersFunction)vtable[13];
			vtable[13] = (void*)&resize_buffers_hook;
			resize_buffers_hook_installed = true;
			DWORD ignored = 0;
			VirtualProtect(&vtable[13], sizeof(void*), protection, &ignored);
		}
	}
	return true;
}

bool d3d11_install_swapchain_present_hook(IDXGISwapChain* swapchain) {
	return install_swapchain_vtable_hooks(swapchain);
}

void d3d11_track_swapchain(IDXGISwapChain* swapchain) {
	remember_swapchain(swapchain);
}

bool d3d11_validate_swapchain(IDXGISwapChain* swapchain) {
	++diagnostics.create_attempts;
	if (swapchain == nullptr) {
		diagnostics.last_backbuffer_result = E_POINTER;
		return false;
	}
	ID3D11Texture2D* back_buffer = nullptr;
	DXGI_SWAP_CHAIN_DESC desc = {};
	if (SUCCEEDED(swapchain->GetDesc(&desc))) {
		diagnostics.last_created_width = desc.BufferDesc.Width;
		diagnostics.last_created_height = desc.BufferDesc.Height;
		diagnostics.last_created_windowed = desc.Windowed != FALSE;
	}
	const HRESULT result =
		swapchain->GetBuffer(0, IID_PPV_ARGS(&back_buffer));
	if (back_buffer != nullptr)
		back_buffer->Release();
	diagnostics.last_backbuffer_result = result;
	if (FAILED(result)) {
		printf("D3D11: new swap chain has no readable back buffer "
			"(0x%08lX)\n", (unsigned long)result);
	}
	return SUCCEEDED(result) && back_buffer != nullptr;
}

void d3d11_forget_swapchain() {
	IDXGISwapChain1* capability = capability_swapchain1;
	capability_swapchain1 = nullptr;
	capability_swapchain = nullptr;
	if (capability != nullptr)
		capability->Release();
	IDXGISwapChain* swapchain = hooked_swapchain;
	hooked_swapchain = nullptr;
	if (swapchain != nullptr)
		swapchain->Release();
	swapchain_is_flip_discard = false;
	swapchain_allows_tearing = false;
	swapchain_is_windowed = true;
}

void d3d11_prepare_swapchain_recreate() {
	if (!d3d11_modules_loaded())
		return;
	d3d11_forget_swapchain();
	X64Imgui::ReleaseDevice();
	x64_overlay_release_device();
}

using ScreenChangeModeFunction = int(__fastcall*)(
	int, int, int, int, int, int);
ScreenChangeModeFunction screen_change_mode_original;

int __fastcall screen_change_mode_hook(
	int screen_size_x, int screen_size_y, int color_bit_depth,
	int change_window, int refresh_rate, int always_run) {
	// DxLib tears down or recreates the device/swap chain inside this call.
	// Release every D3D11 object that would otherwise keep the old device or
	// swap chain alive, then let DxLib perform the transition.
	++diagnostics.screen_changes;
	diagnostics.last_screen_change_width = screen_size_x;
	diagnostics.last_screen_change_height = screen_size_y;
	diagnostics.last_screen_change_refresh = refresh_rate;
	d3d11_prepare_swapchain_recreate();
	diagnostics.last_screen_change_result = screen_change_mode_original(
		screen_size_x, screen_size_y, color_bit_depth,
		change_window, refresh_rate, always_run);
	return diagnostics.last_screen_change_result;
}

bool d3d11_install_screen_change_hook(uintptr_t address) {
	static const uint8_t expected[] = {
		0x4C, 0x8B, 0xDC, 0x49, 0x89, 0x5B, 0x20, 0x55,
		0x56, 0x57, 0x41, 0x54, 0x41, 0x55,
	};
	if (address == 0 ||
		memcmp((const void*)address, expected, sizeof(expected)) != 0)
		return false;
	screen_change_mode_original = (ScreenChangeModeFunction)
		install_x64_detour((void*)address, (void*)&screen_change_mode_hook,
			sizeof(expected));
	return screen_change_mode_original != nullptr;
}

UINT d3d11_fullscreen_refresh_override(HWND window, UINT width, UINT height) {
	MONITORINFOEXA info = {};
	info.cbSize = sizeof(info);
	if (!GetMonitorInfoA(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &info))
		return 0;
	switch (Config::StartupRefreshRate) {
		case TargetRefreshRate::Max: {
			DEVMODEA current = {};
			current.dmSize = sizeof(current);
			if (!EnumDisplaySettingsA(info.szDevice, ENUM_CURRENT_SETTINGS,
					&current) || current.dmDisplayFrequency <= 1)
				return 0;
			const UINT wanted = current.dmDisplayFrequency == 59
				? 60 : current.dmDisplayFrequency;
			DEVMODEA mode = {};
			mode.dmSize = sizeof(mode);
			for (DWORD index = 0;
				EnumDisplaySettingsA(info.szDevice, index, &mode); ++index) {
				if (mode.dmPelsWidth != width ||
					mode.dmPelsHeight != height ||
					mode.dmBitsPerPel != 32)
					continue;
				const UINT hz = mode.dmDisplayFrequency == 59
					? 60 : mode.dmDisplayFrequency;
				if (hz == wanted)
					return wanted;
			}
			return 0;
		}
		case TargetRefreshRate::Sixty:
			return 60;
		case TargetRefreshRate::MultipleOfSixty: {
			UINT best = 0;
			DEVMODEA mode = {};
			mode.dmSize = sizeof(mode);
			for (DWORD index = 0;
				EnumDisplaySettingsA(info.szDevice, index, &mode); ++index) {
				if (mode.dmPelsWidth != width ||
					mode.dmPelsHeight != height ||
					mode.dmBitsPerPel != 32)
					continue;
				const UINT hz = mode.dmDisplayFrequency;
				if (hz == 0 || (hz != 59 && hz % 60 != 0))
					continue;
				const UINT normalized = hz == 59 ? 60 : hz;
				if (normalized > best)
					best = normalized;
			}
			return best;
		}
		default:
			return 0;
	}
}

bool d3d11_modules_loaded() {
	return GetModuleHandleW(L"d3d11.dll") != nullptr &&
		GetModuleHandleW(L"dxgi.dll") != nullptr;
}

void d3d11_clear_current_depth() {
	if (hooked_swapchain == nullptr || shutting_down ||
		!d3d11_modules_loaded())
		return;
	ID3D11Device* device = nullptr;
	if (FAILED(hooked_swapchain->GetDevice(
			__uuidof(ID3D11Device), (void**)&device)) ||
		device == nullptr) {
		return;
	}
	ID3D11DeviceContext* context = nullptr;
	device->GetImmediateContext(&context);
	if (context != nullptr) {
		ID3D11RenderTargetView* target = nullptr;
		ID3D11DepthStencilView* depth = nullptr;
		context->OMGetRenderTargets(1, &target, &depth);
		if (depth != nullptr) {
			context->ClearDepthStencilView(
				depth, D3D11_CLEAR_DEPTH, 1.0f, 0);
			depth->Release();
		}
		if (target != nullptr)
			target->Release();
		context->Release();
	}
	device->Release();
}

void d3d11_begin_shutdown() {
	InterlockedExchange(&shutting_down, 1);
}

void d3d11_shutdown() {
	d3d11_begin_shutdown();
	d3d11_forget_swapchain();
	original_present = nullptr;
	original_resize_buffers = nullptr;
	swapchain_present_hook_installed = false;
	resize_buffers_hook_installed = false;
}

bool d3d11_is_shutting_down() {
	return shutting_down != 0;
}

bool d3d11_swapchain_is_tracked() {
	return hooked_swapchain != nullptr;
}

bool d3d11_swapchain_is_flip_discard() {
	return swapchain_is_flip_discard;
}

bool d3d11_swapchain_is_windowed() {
	return swapchain_is_windowed;
}

bool d3d11_swapchain_allows_tearing() {
	return swapchain_allows_tearing;
}

void d3d11_write_diagnostics(FILE* file) {
	if (file == nullptr)
		return;
	fprintf(file,
		"d3d11: creates %lu, screen changes %lu, last GetBuffer 0x%08lX, "
		"resize 0x%08lX\n",
		diagnostics.create_attempts, diagnostics.screen_changes,
		(unsigned long)diagnostics.last_backbuffer_result,
		(unsigned long)diagnostics.last_resize_result);
	fprintf(file,
		"d3d11 last resize: %ux%u format %u flags 0x%X, tearing kept %d, "
		"present hook %d, resize hook %d\n",
		diagnostics.last_resize_width, diagnostics.last_resize_height,
		diagnostics.last_resize_format, diagnostics.last_resize_flags,
		diagnostics.last_resize_kept_tearing ? 1 : 0,
		swapchain_present_hook_installed ? 1 : 0,
		resize_buffers_hook_installed ? 1 : 0);
	fprintf(file,
		"d3d11 last present: %ux%u at %u/%uHz, windowed %d; "
		"screen change %dx%d refresh %d result 0x%08X\n",
		diagnostics.last_present_width, diagnostics.last_present_height,
		diagnostics.last_present_refresh_numerator,
		diagnostics.last_present_refresh_denominator,
		diagnostics.last_present_windowed ? 1 : 0,
		diagnostics.last_screen_change_width,
		diagnostics.last_screen_change_height,
		diagnostics.last_screen_change_refresh,
		(unsigned)diagnostics.last_screen_change_result);
	fprintf(file, "d3d11 last created: %ux%u, windowed %d\n",
		diagnostics.last_created_width, diagnostics.last_created_height,
		diagnostics.last_created_windowed ? 1 : 0);
	fprintf(file, "d3d11 last window client: %ldx%ld\n",
		diagnostics.last_window_width, diagnostics.last_window_height);
	fprintf(file, "d3d11 last viewport: %ux%u at %u,%u\n",
		diagnostics.last_viewport_width,
		diagnostics.last_viewport_height,
		diagnostics.last_viewport_top_left_x,
		diagnostics.last_viewport_top_left_y);
}

void d3d11_prepare_flip_discard(DXGI_SWAP_CHAIN_DESC1* desc,
	bool allow_tearing) {
	if (desc == nullptr)
		return;
	desc->SampleDesc.Count = 1;
	desc->SampleDesc.Quality = 0;
	desc->BufferCount = desc->BufferCount < 2 ? 2 : desc->BufferCount;
	desc->Scaling = DXGI_SCALING_STRETCH;
	desc->SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
	desc->AlphaMode = DXGI_ALPHA_MODE_IGNORE;
	desc->Flags &= ~(DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH |
		DXGI_SWAP_CHAIN_FLAG_GDI_COMPATIBLE);
	if (allow_tearing)
		desc->Flags |= DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;
	else
		desc->Flags &= ~DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;
}

void d3d11_prepare_flip_discard(DXGI_SWAP_CHAIN_DESC* desc,
	bool allow_tearing) {
	if (desc == nullptr)
		return;
	desc->SampleDesc.Count = 1;
	desc->SampleDesc.Quality = 0;
	desc->BufferCount = desc->BufferCount < 2 ? 2 : desc->BufferCount;
	desc->SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
	desc->Flags &= ~(DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH |
		DXGI_SWAP_CHAIN_FLAG_GDI_COMPATIBLE);
	if (allow_tearing)
		desc->Flags |= DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;
	else
		desc->Flags &= ~DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;
}
