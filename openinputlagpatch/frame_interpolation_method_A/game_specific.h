#pragma once

#include "full_redraw.h"

struct ExtraFloatState;

// The stage hooks and the menu fade run inside the original game callbacks.
namespace FullRedraw {
	extern bool in_extra;
	void SaveText10();
	void RestoreText10();
	void RestoreFps10(bool as_presentation);
	void SaveText13();
	void RestoreText13();
	void SaveText20();
	void RestoreText20();
	bool CanShake20(ExtraFloatState* back, ExtraFloatState* front);
	int BeginMenuFade6();
	void EndMenuFade6(int after);
	bool PhotoPass125(IDirect3DDevice9* device, float t);
	bool CameraPass143(float t);
}
