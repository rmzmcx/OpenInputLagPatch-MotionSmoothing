#pragma once

struct IDirect3DDevice9;

namespace FullRedraw {
	void Present8(float t);
	bool Present9(float t, IDirect3DDevice9* device = nullptr);
	void Render9();
}
