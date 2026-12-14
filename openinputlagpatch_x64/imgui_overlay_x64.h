#pragma once

#include "frame_interpolation/interpolation_diag.h"

struct ID3D11Device;
struct ID3D11DeviceContext;

namespace X64Imgui {
	bool Enabled();
	bool IsOpen();
	void Toggle();

	// Creates the ImGui context and installs the Win32/D3D11 backends for the swap chain.
	bool Install(void* hwnd, ID3D11Device* device, ID3D11DeviceContext* context);

	// Builds one frame. width and height are the swap chain's back buffer size.
	void NewFrame(int width, int height);

	// Draws the panels and submits the draw data to the current D3D11 render target.
	void Render();
	// Releases the D3D11 backend objects before the game recreates the device
	// or swap chain. The ImGui context and Win32 backend stay alive.
	void ReleaseDevice();
	void Shutdown();

	bool WantsMouse();
	bool HotkeyDown(const char* text);
}
