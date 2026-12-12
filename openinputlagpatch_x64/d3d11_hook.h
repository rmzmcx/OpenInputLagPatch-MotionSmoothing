#pragma once

#include <Windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <stdio.h>

bool d3d11_install_present_hook(uintptr_t game_present_call);
bool d3d11_install_swapchain_present_hook(IDXGISwapChain* swapchain);
void d3d11_track_swapchain(IDXGISwapChain* swapchain);
bool d3d11_validate_swapchain(IDXGISwapChain* swapchain);
void d3d11_forget_swapchain();
void d3d11_prepare_swapchain_recreate();
bool d3d11_install_screen_change_hook(uintptr_t address);
UINT d3d11_fullscreen_refresh_override(HWND window, UINT width, UINT height);
bool d3d11_modules_loaded();
void d3d11_clear_current_depth();
void d3d11_begin_shutdown();
void d3d11_shutdown();
bool d3d11_is_shutting_down();
bool d3d11_swapchain_is_tracked();
bool d3d11_swapchain_is_flip_discard();
bool d3d11_swapchain_is_windowed();
bool d3d11_swapchain_allows_tearing();
void d3d11_write_diagnostics(FILE* file);
void d3d11_prepare_flip_discard(DXGI_SWAP_CHAIN_DESC1* desc,
	bool allow_tearing);
void d3d11_prepare_flip_discard(DXGI_SWAP_CHAIN_DESC* desc,
	bool allow_tearing);
