#include <Windows.h>
#include <string.h>
#include "common.h"
#include "sha256.h"
#ifndef OILP_LOADER
#include "games\touhou6nc.h"
#include "games\touhou6c.h"
#endif
#include "x64_games.h"

namespace {
X64Game active_game = X64Game::Unknown;

struct X64GameVersion {
	X64Game game;
	const char* hash;
	const wchar_t* name;
	const char* display_name;
	const char* version;
};

bool active_hash_matched;

const X64GameVersion versions[] = {
	{
		X64Game::Th06ncV107a,
		"07850c8c6e469c0e82c13423e6d0d096a88d693455bdacacbb44c0aa3bcce473",
		L"th06nc v1.07a",
		"TH06NC",
		"v1.07a",
	},
	{
		X64Game::Th06ncV107b,
		"48630a42a2eb6762d0db2a7e0d151203efbe67220fef7d2f9d0d51857928ac82",
		L"th06nc v1.07b",
		"TH06NC",
		"v1.07b",
	},
	{
		X64Game::Th06ncV108,
		"ef36252b990b9b4a402f7e1730758b3af0e924b7ed21f14c2df726987534c90d",
		L"th06nc v1.08",
		"TH06NC",
		"v1.08",
	},
	{
		X64Game::Th06ncV109,
		"aaaf4bb974a4e652cd5a7a573af6c28104d5d413d7594df9115358c053f23b55",
		L"th06nc v1.09",
		"TH06NC",
		"v1.09",
	},
	{
		X64Game::Th06cV103a,
		"581f6c679100eebe2baf33cc786ad8c2d6306b86e0ee1b3cb945692320067ed6",
		L"th06c v1.03a",
		"TH06C",
		"v1.03a",
	},
	{
		X64Game::Th06cV103b,
		"aeca09e93af7a4c74e2ee29a57bb75a022b37516c57f05315b1553c5db32562d",
		L"th06c v1.03b",
		"TH06C",
		"v1.03b",
	},
};

X64GameDetection match_game_name(const wchar_t* path) {
	const wchar_t* name = path;
	for (const wchar_t* cursor = path; *cursor != L'\0'; ++cursor) {
		if (*cursor == L'\\' || *cursor == L'/')
			name = cursor + 1;
	}
	if (_wcsicmp(name, L"th06nc.exe") == 0 ||
		_wcsicmp(name, L"th06nc v1.07a.exe") == 0 ||
		_wcsicmp(name, L"th06nc_v1.07a.exe") == 0) {
		return { X64Game::Th06ncV107a, false };
	}
	if (_wcsicmp(name, L"th06nc v1.07b.exe") == 0 ||
		_wcsicmp(name, L"th06nc_v1.07b.exe") == 0) {
		return { X64Game::Th06ncV107b, false };
	}
	if (_wcsicmp(name, L"th06nc v1.08.exe") == 0 ||
		_wcsicmp(name, L"th06nc_v1.08.exe") == 0) {
		return { X64Game::Th06ncV108, false };
	}
	if (_wcsicmp(name, L"th06nc v1.09.exe") == 0 ||
		_wcsicmp(name, L"th06nc_v1.09.exe") == 0) {
		return { X64Game::Th06ncV109, false };
	}
	if (_wcsicmp(name, L"th06c v1.03b.exe") == 0 ||
		_wcsicmp(name, L"th06c_v1.03b.exe") == 0) {
		return { X64Game::Th06cV103b, false };
	}
	if (_wcsicmp(name, L"th06c.exe") == 0 ||
		_wcsicmp(name, L"th06c v1.03a.exe") == 0 ||
		_wcsicmp(name, L"th06c_v1.03a.exe") == 0) {
		return { X64Game::Th06cV103a, false };
	}
	return { X64Game::Unknown, false };
}
}

X64GameDetection detect_game_file(const wchar_t* path) {
	DWORD type;
	if (!GetBinaryTypeW(path, &type) || type != SCS_64BIT_BINARY)
		return { X64Game::Unknown, false };

	char hash[SHA256_BLOCK_SIZE * 2 + 1] = {};
	if (!sha256_file((wchar_t*)path, hash))
		return match_game_name(path);
	for (const X64GameVersion& version : versions) {
		if (strcmp(hash, version.hash) == 0)
			return { version.game, true };
	}
	return match_game_name(path);
}

X64GameDetection detect_current_game() {
	wchar_t path[1024] = {};
	if (!GetModuleFileNameW(nullptr, path, _countof(path)))
		return { X64Game::Unknown, false };
	const X64GameDetection detection = detect_game_file(path);
	active_game = detection.game;
	active_hash_matched = detection.hash_matched;
	return detection;
}

X64GameInfo current_game_info() {
	for (const X64GameVersion& version : versions) {
		if (version.game == active_game)
			return { version.display_name, version.version };
	}
	return { "Unknown", "" };
}

bool current_game_is_original() {
	return active_hash_matched;
}

const wchar_t* game_name(X64Game game) {
	for (const X64GameVersion& version : versions) {
		if (version.game == game)
			return version.name;
	}
	return L"Unknown x64 game";
}

const wchar_t* game_steam_appid(X64Game game) {
	switch (game) {
	case X64Game::Th06ncV107a:
	case X64Game::Th06ncV107b:
	case X64Game::Th06ncV108:
	case X64Game::Th06ncV109:
	case X64Game::Th06cV103a:
		return L"4659620";
	case X64Game::Th06cV103b:
		return L"4924840";
	default:
		return nullptr;
	}
}

#ifndef OILP_LOADER
X64GamePatchFunction game_patch_function(X64Game game) {
	switch (game) {
	case X64Game::Th06ncV107a:
		return th06nc_install_patches_107a;
	case X64Game::Th06ncV107b:
		return th06nc_install_patches_107b;
	case X64Game::Th06ncV108:
		return th06nc_install_patches_108;
	case X64Game::Th06ncV109:
		return th06nc_install_patches_109;
	case X64Game::Th06cV103a:
		return th06c_install_patches_103a;
	case X64Game::Th06cV103b:
		return th06c_install_patches_103b;
	default:
		return nullptr;
	}
}

ReplayCallback game_replay_callback(X64Game game) {
	switch (game) {
	case X64Game::Th06ncV107a:
	case X64Game::Th06ncV107b:
	case X64Game::Th06ncV108:
	case X64Game::Th06ncV109:
		return th06nc_replay_callback;
	case X64Game::Th06cV103a:
	case X64Game::Th06cV103b:
		return th06c_replay_callback;
	default:
		return nullptr;
	}
}

void x64_apply_replay_fast_rate() {
	switch (active_game) {
	case X64Game::Th06ncV107a:
	case X64Game::Th06ncV107b:
	case X64Game::Th06ncV108:
	case X64Game::Th06ncV109:
		th06nc_apply_replay_fast_rate();
		break;
	case X64Game::Th06cV103a:
	case X64Game::Th06cV103b:
		th06c_apply_replay_fast_rate();
		break;
	default:
		break;
	}
}
#endif
