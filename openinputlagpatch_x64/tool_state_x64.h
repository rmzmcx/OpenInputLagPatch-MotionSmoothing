#pragma once

#include <Windows.h>

// Locates the tool frame state that thprac keeps in its module data.
//
// The x86 ToolState also performs a final active draw test. thprac64 does
// not export its draw entry, so this port uses the same 2 -> 0 behavior over
// several frames and only accepts a unique candidate.
namespace ToolStateX64 {
	HMODULE Module();
	void BeginFrame(bool tool_active);
	void EndFrame(bool tool_active);
	void ReadyToDraw();
	bool HasState();
	void UseState(volatile LONG* state);
}
