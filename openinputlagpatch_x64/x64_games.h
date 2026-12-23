#pragma once

#include <Windows.h>
#include "fps_target.h"

enum class X64Game {
	Unknown,
	Th06ncV107a,
	Th06ncV107b,
	Th06ncV108,
	Th06ncV109,
	Th06cV103a,
	Th06cV103b,
};

typedef void (*X64GamePatchFunction)();

struct X64GameDetection {
	X64Game game;
	bool hash_matched;
};

struct X64GameInfo {
	const char* name;
	const char* version;
};

X64GameDetection detect_game_file(const wchar_t* path);
X64GameDetection detect_current_game();
X64GameInfo current_game_info();
bool current_game_is_original();
const wchar_t* game_name(X64Game game);
const wchar_t* game_steam_appid(X64Game game);
#ifndef OILP_LOADER
X64GamePatchFunction game_patch_function(X64Game game);
ReplayCallback game_replay_callback(X64Game game);
void x64_apply_replay_fast_rate();
#endif
