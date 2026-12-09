#pragma once

#ifdef OILP_UI_TEXT_EDITOR
namespace EditorInput {
	void Install();
	void SetBlocked(bool blocked);
	bool Blocked();
}
#endif
