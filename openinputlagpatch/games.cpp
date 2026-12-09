// Game detection

#include <Windows.h>
#include <vector>
#include "sha256.h"
#include "config.h"
#include "common.h"
#include "games.h"
#include "games_def.h"
#include "games_name.h"

static const GameInfo game_display_info[] = {
	{ "custom.exe", "" },
	{ "TH06", "v1.02h" },
	{ "TH10", "v1.00a" },
	{ "TH07", "v1.00b" },
	{ "TH08", "v1.00d" },
	{ "TH09", "v1.50a" },
	{ "TH11", "v1.00a" },
	{ "TH12", "v1.00b" },
	{ "TH13", "v1.00c" },
	{ "TH14", "v1.00b" },
	{ "TH15", "v1.00b" },
	{ "TH16", "v1.00a" },
	{ "TH17", "v1.00b" },
	{ "TH18", "v1.00a" },
	{ "TH09.5", "v1.02a" },
	{ "TH12.5", "v1.00a" },
	{ "TH12.8", "v1.00a" },
	{ "TH14.3", "v1.00a" },
	{ "TH16.5", "v1.00a" },
	{ "TH18.5", "v1.00a" },
	{ "TH19", "v1.10c" },
	{ "TH20", "v1.00c" },
	{ "TH19", "v1.00a" },
};
static_assert(sizeof(game_display_info) / sizeof(game_display_info[0]) ==
	(size_t)TouhouGame::MaxValue, "Forgot to update game_display_info");

static bool current_game_original;

// Try to detect the current game
static TouhouGame detect_game_uncached() {
	current_game_original = false;
	if (Config::GameOverride != TouhouGame::Unknown) {
		printf("Game is being overridden to %s, things are probably about to break!\n", game_to_string[(size_t)Config::GameOverride]);
		return Config::GameOverride;
	}

	// Get the path to the game's executable
	wchar_t game_path[1024] = {};
	if (!GetModuleFileName(NULL, game_path, 1024)) {
		queue_ui_message(UiMessage_GamePathUnavailable, MB_ICONERROR, true);
		return TouhouGame::Unknown;
	}

	GameNameMatch filename_match = match_game_from_executable_name(game_path);
	TouhouGame filename_game = filename_match.game;

	// Hash it first. A recognized hash is authoritative and needs no warning.
	char hash_str[SHA256_BLOCK_SIZE * 2 + 1] = {};
	if (!sha256_file(game_path, hash_str)) {
		if (filename_game != TouhouGame::Unknown) {
			printf("Could not hash the game; executable name suggests %s\n",
				game_to_string[(size_t)filename_game]);
			queue_ui_message(UiMessage_NonOriginalGame, MB_OK | MB_ICONWARNING, false,
				filename_match.display_name);
			return filename_game;
		}
		queue_ui_message(UiMessage_GameHashFailed, MB_ICONERROR, true);
		return TouhouGame::Unknown;
	}
	printf("Game hash: %s\n", hash_str);

	// Check if the game matches any known hashes
	for (size_t i = 0; i < game_hashes.size(); i++) {
		for (size_t j = 0; j < game_hashes[i].size(); j++) {
			if (!strcmp(hash_str, game_hashes[i][j])) {
				printf("Detected game: %s\n", game_to_string[i]);
				current_game_original = (j == 0);
				return (TouhouGame)i;
			}
		}
	}

	// Filename fallback keeps modified or repacked variants usable, but their patch layout is no
	// longer backed by the hash of the exact executable.
	if (filename_game != TouhouGame::Unknown) {
		printf("Unrecognized game hash; executable name suggests %s\n",
			game_to_string[(size_t)filename_game]);
		queue_ui_message(UiMessage_NonOriginalGame, MB_OK | MB_ICONWARNING, false,
			filename_match.display_name);
		return filename_game;
	}

	queue_ui_message(UiMessage_UnsupportedGame, MB_ICONERROR, true);
	return TouhouGame::Unknown;
}

// Same as detect_game_uncached, but hashing the game's executable and showing an error if it
// can't be identified only happens once
TouhouGame detect_game() {
	static bool detected = false;
	static TouhouGame result = TouhouGame::Unknown;

	if (detected)
		return result;
	detected = true;

	result = detect_game_uncached();
	return result;
}

GameInfo current_game_info() {
	const TouhouGame game = detect_game();
	if (game < TouhouGame::Custom || game >= TouhouGame::MaxValue)
		return { "Unknown", "" };
	return game_display_info[(size_t)game];
}

bool current_game_is_original() {
	return current_game_original;
}

// Get the per-game patch function for a specified game
GamePatchFunction get_patch_function(TouhouGame game) {
	return game_to_patch_function[(size_t)game];
}

// Get the replay callback for a specified game
// If replay detection is unimplemented, this will return null
ReplayCallback get_replay_callback(TouhouGame game) {
	return game_to_replay_callback[(size_t)game];
}

// Get the diagnostics writer for a specified game
// Games whose diagnostics are unimplemented return null
DiagDumpFunction get_diag_dump_function(TouhouGame game) {
	switch (game) {
	case TouhouGame::Th6: return th6_diag_dump;
	case TouhouGame::Th7: return th7_diag_dump;
	case TouhouGame::Th8: return th8_diag_dump;
	case TouhouGame::Th9: return th9_diag_dump;
	case TouhouGame::Th95: return th95_diag_dump;
	case TouhouGame::Th10: return th10_diag_dump;
	case TouhouGame::Th11: return th11_diag_dump;
	case TouhouGame::Th12: return th12_diag_dump;
	case TouhouGame::Th125: return th125_diag_dump;
	case TouhouGame::Th128: return th128_diag_dump;
	case TouhouGame::Th13: return th13_diag_dump;
	case TouhouGame::Th143: return th143_diag_dump;
	case TouhouGame::Th14: return th14_diag_dump;
	case TouhouGame::Th15: return th15_diag_dump;
	case TouhouGame::Th16: return th16_diag_dump;
	case TouhouGame::Th165: return th165_diag_dump;
	case TouhouGame::Th17: return th17_diag_dump;
	case TouhouGame::Th18: return th18_diag_dump;
	case TouhouGame::Th185: return th185_diag_dump;
	case TouhouGame::Th19: return th19_diag_dump;
	case TouhouGame::Th20: return th20_diag_dump;
	default: return nullptr;
	}
}
