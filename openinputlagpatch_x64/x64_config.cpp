#include <Windows.h>
#include <limits.h>
#include <shlwapi.h>
#include <stdio.h>
#include <string.h>
#include "config.h"
#include "default_ini.h"
#include "x64_config.h"

int Config::GameFPS = 60;
BOOL Config::ReplaySpeedControl = TRUE;
int Config::ReplaySkipFPS = 480;
int Config::ReplaySlowFPS = 30;
UINT Config::BltPrepareTime = 2;
SleepType Config::Sleep = SleepType::Vpatch;
int Config::ShowOverlay = 1;
TargetRefreshRate Config::FullscreenRefreshRate = TargetRefreshRate::Max;
TargetRefreshRate Config::StartupRefreshRate = TargetRefreshRate::Max;
BOOL Config::DebugConsole = FALSE;
BOOL Config::UseInGameImguiOverlay = TRUE;
BOOL Config::ShowPatchAppliedMessage = TRUE;
BOOL Config::CheckForUpdates = TRUE;
BOOL Config::ShowInterpolationDiagnostics = FALSE;
char Config::OverlayKey[64] = "Ctrl+Shift+O";
char Config::DiagKey[64] = "I";
int Config::Language = 0;
#ifdef OILP_UI_TEXT_EDITOR
BOOL Config::DeveloperTextEditor = TRUE;
#else
BOOL Config::DeveloperTextEditor = FALSE;
#endif

UINT X64Config::ReplayFastRate = 8;

// Both native replay loops run one normal update and seven extra updates.
UINT X64Config::EffectiveReplayFastRate() {
	return Config::ReplaySpeedControl ? ReplayFastRate : 8;
}

UINT X64Config::ReplaySlowDiv = 2;
BOOL X64Config::ForceFlipDiscard = TRUE;
BOOL X64Config::AllowTearing = TRUE;
int X64Config::Interpolation = 1;
UINT X64Config::InterpolationFPS = 0;
BOOL X64Config::InterpolateBulletsAndLasers = TRUE;
BOOL X64Config::InterpolatePlayerBody = TRUE;
BOOL X64Config::InterpolatePlayerShots = TRUE;

namespace {
const wchar_t* const config_name = L"openinputlagpatch_x64.ini";

bool write_default_config(const wchar_t* path, DWORD creation) {
	HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, nullptr, creation,
		FILE_ATTRIBUTE_NORMAL, nullptr);
	if (file == INVALID_HANDLE_VALUE)
		return false;

	HMODULE module = nullptr;
	GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
		GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
		(LPCWSTR)&write_default_config, &module);
	HRSRC resource = module != nullptr
		? FindResourceW(module, MAKEINTRESOURCEW(IDR_DEFAULT_INI), RT_RCDATA)
		: nullptr;
	bool wrote = false;
	if (resource != nullptr) {
		const DWORD size = SizeofResource(module, resource);
		HGLOBAL loaded = LoadResource(module, resource);
		const void* data = loaded != nullptr ? LockResource(loaded) : nullptr;
		DWORD written = 0;
		wrote = data != nullptr && size != 0 &&
			WriteFile(file, data, size, &written, nullptr) && written == size;
	}
	CloseHandle(file);
	return wrote;
}

bool global_config_path(wchar_t* path, size_t path_count) {
	wchar_t appdata[MAX_PATH] = {};
	const DWORD length = GetEnvironmentVariableW(L"APPDATA", appdata, _countof(appdata));
	if (length == 0 || length >= _countof(appdata))
		return false;

	wchar_t directory[MAX_PATH] = {};
	wcscpy_s(directory, appdata);
	PathAppendW(directory, L"ShanghaiAlice");
	CreateDirectoryW(directory, nullptr);
	PathAppendW(directory, L"oilp_custom");
	CreateDirectoryW(directory, nullptr);

	wcscpy_s(path, path_count, directory);
	PathAppendW(path, config_name);
	if (PathFileExistsW(path))
		return true;
	return write_default_config(path, CREATE_NEW) || PathFileExistsW(path);
}

bool local_config_path(wchar_t* path, size_t path_count) {
	if (path == nullptr || path_count == 0 ||
		!GetModuleFileNameW(nullptr, path, (DWORD)path_count)) {
		return false;
	}
	PathRemoveFileSpecW(path);
	PathAppendW(path, config_name);
	return true;
}

void load_config_file(const wchar_t* config_path) {
	Config::GameFPS = GetPrivateProfileIntW(
		L"Option", L"GameFPS", Config::GameFPS, config_path);
	Config::ReplaySpeedControl = GetPrivateProfileIntW(
		L"Option", L"ReplaySpeedControl", Config::ReplaySpeedControl, config_path);
	X64Config::ReplayFastRate = GetPrivateProfileIntW(
		L"Option", L"ReplayFastRate", X64Config::ReplayFastRate, config_path);
	int slow_div = GetPrivateProfileIntW(
		L"Option", L"ReplaySlowDiv", INT_MIN, config_path);
	if (slow_div == INT_MIN) {
		wchar_t legacy_rate[64] = {};
		GetPrivateProfileStringW(L"Option", L"ReplaySlowRate", L"",
			legacy_rate, _countof(legacy_rate), config_path);
		if (legacy_rate[0] != L'\0') {
			const double rate = _wtof(legacy_rate);
			if (rate > 0.0)
				slow_div = (int)(1.0 / rate + 0.5);
		}
	}
	if (slow_div != INT_MIN)
		X64Config::ReplaySlowDiv = (UINT)slow_div;
	Config::ShowOverlay = GetPrivateProfileIntW(
		L"Option", L"ShowOverlay", Config::ShowOverlay, config_path);
	Config::BltPrepareTime = GetPrivateProfileIntW(
		L"Option", L"BltPrepareTime", Config::BltPrepareTime, config_path);
	Config::Sleep = (SleepType)GetPrivateProfileIntW(
		L"Option", L"Sleep", (int)Config::Sleep, config_path);
	Config::FullscreenRefreshRate = (TargetRefreshRate)GetPrivateProfileIntW(
		L"Option", L"FullscreenRefreshRate",
		(int)Config::FullscreenRefreshRate, config_path);
	Config::DebugConsole = GetPrivateProfileIntW(
		L"Option", L"DebugConsole", Config::DebugConsole, config_path);
	Config::UseInGameImguiOverlay = GetPrivateProfileIntW(
		L"Imgui", L"UseInGameImguiOverlay", Config::UseInGameImguiOverlay, config_path);
	Config::ShowPatchAppliedMessage = GetPrivateProfileIntW(
		L"Imgui", L"ShowPatchAppliedMessage", Config::ShowPatchAppliedMessage, config_path);
	Config::ShowInterpolationDiagnostics = GetPrivateProfileIntW(
		L"Imgui", L"ShowInterpolationDiagnostics",
		Config::ShowInterpolationDiagnostics, config_path);
	auto read_hotkey = [config_path](const wchar_t* key, char* target, int capacity) {
		wchar_t value[64] = {};
		if (GetPrivateProfileStringW(L"Imgui", key, L"", value, _countof(value), config_path))
			WideCharToMultiByte(CP_UTF8, 0, value, -1, target, capacity, nullptr, nullptr);
	};
	read_hotkey(L"OverlayKey", Config::OverlayKey, sizeof(Config::OverlayKey));
	read_hotkey(L"DiagKey", Config::DiagKey, sizeof(Config::DiagKey));
	Config::Language = GetPrivateProfileIntW(
		L"Imgui", L"Language", Config::Language, config_path);
	Config::DeveloperTextEditor = GetPrivateProfileIntW(
		L"Imgui", L"DeveloperTextEditor", Config::DeveloperTextEditor, config_path);
	const int missing = INT_MIN;
	int force_flip = GetPrivateProfileIntW(
		L"Rendering", L"ForceFlipDiscard", missing, config_path);
	if (force_flip == missing)
		force_flip = GetPrivateProfileIntW(L"Option", L"ForceFlipDiscard",
			(int)X64Config::ForceFlipDiscard, config_path);
	X64Config::ForceFlipDiscard = (BOOL)force_flip;
	int allow_tearing = GetPrivateProfileIntW(
		L"Rendering", L"AllowTearing", missing, config_path);
	if (allow_tearing == missing)
		allow_tearing = GetPrivateProfileIntW(L"Option", L"AllowTearing",
			(int)X64Config::AllowTearing, config_path);
	X64Config::AllowTearing = (BOOL)allow_tearing;
	wchar_t interpolation[64] = {};
	GetPrivateProfileStringW(L"Rendering", L"Interpolation", L"\x1",
		interpolation, _countof(interpolation), config_path);
	if (interpolation[0] == L'\x1')
		GetPrivateProfileStringW(L"Interpolation", L"Interpolation", L"\x1",
			interpolation, _countof(interpolation), config_path);
	if (interpolation[0] != L'\x1') {
		if (interpolation[0] == L'*') {
			X64Config::Interpolation = 0;
			X64Config::InterpolationFPS = (UINT)_wtoi(interpolation + 1);
		} else {
			X64Config::Interpolation = _wtoi(interpolation);
			X64Config::InterpolationFPS = 0;
		}
	}
	auto rendering_setting = [config_path](const wchar_t* key, int current) {
		const int value = GetPrivateProfileIntW(L"Rendering", key, INT_MIN,
			config_path);
		return value != INT_MIN
			? value
			: GetPrivateProfileIntW(L"Interpolation", key, current,
				config_path);
	};
	int bullets_and_lasers = GetPrivateProfileIntW(L"Rendering",
		L"BulletsAndLasers", INT_MIN, config_path);
	if (bullets_and_lasers == INT_MIN) {
		const int enemy_bullets = GetPrivateProfileIntW(L"Interpolation",
			L"EnemyBullets", (int)X64Config::InterpolateBulletsAndLasers,
			config_path);
		const int lasers = GetPrivateProfileIntW(L"Interpolation", L"Lasers",
			(int)X64Config::InterpolateBulletsAndLasers, config_path);
		bullets_and_lasers = enemy_bullets && lasers;
	}
	X64Config::InterpolateBulletsAndLasers = (BOOL)bullets_and_lasers;
	X64Config::InterpolatePlayerBody = (BOOL)rendering_setting(L"PlayerBody",
		(int)X64Config::InterpolatePlayerBody);
	X64Config::InterpolatePlayerShots = (BOOL)rendering_setting(L"PlayerShots",
		(int)X64Config::InterpolatePlayerShots);
}

void reset_config_defaults() {
	Config::GameFPS = 60;
	Config::ReplaySpeedControl = TRUE;
	Config::ReplaySkipFPS = 480;
	Config::ReplaySlowFPS = 30;
	Config::BltPrepareTime = 2;
	Config::Sleep = SleepType::Vpatch;
	Config::ShowOverlay = 1;
	Config::FullscreenRefreshRate = TargetRefreshRate::Max;
	Config::DebugConsole = FALSE;
	Config::UseInGameImguiOverlay = TRUE;
	Config::ShowPatchAppliedMessage = TRUE;
	Config::CheckForUpdates = TRUE;
	Config::ShowInterpolationDiagnostics = FALSE;
	strcpy_s(Config::OverlayKey, "Ctrl+Shift+O");
	strcpy_s(Config::DiagKey, "I");
	Config::Language = 0;
#ifdef OILP_UI_TEXT_EDITOR
	Config::DeveloperTextEditor = TRUE;
#else
	Config::DeveloperTextEditor = FALSE;
#endif

	X64Config::ReplayFastRate = 8;
	X64Config::ReplaySlowDiv = 2;
	X64Config::ForceFlipDiscard = TRUE;
	X64Config::AllowTearing = TRUE;
	X64Config::Interpolation = 1;
	X64Config::InterpolationFPS = 0;
	X64Config::InterpolateBulletsAndLasers = TRUE;
	X64Config::InterpolatePlayerBody = TRUE;
	X64Config::InterpolatePlayerShots = TRUE;
}
}

bool Config::GlobalConfigPath(wchar_t* path, size_t path_count) {
	return global_config_path(path, path_count);
}

bool Config::LocalConfigPath(wchar_t* path, size_t path_count) {
	return local_config_path(path, path_count);
}

bool Config::HasLocalConfig() {
	wchar_t path[1024] = {};
	return local_config_path(path, _countof(path)) && PathFileExistsW(path);
}

bool Config::ActiveConfigPath(wchar_t* path, size_t path_count) {
	return HasLocalConfig()
		? local_config_path(path, path_count)
		: global_config_path(path, path_count);
}

bool Config::ResetGlobalConfig() {
	wchar_t path[1024] = {};
	return global_config_path(path, _countof(path)) &&
		write_default_config(path, CREATE_ALWAYS);
}

bool Config::CreateLocalConfig() {
	wchar_t local[1024] = {};
	wchar_t active[1024] = {};
	if (!local_config_path(local, _countof(local)) || PathFileExistsW(local))
		return true;
	if (!ActiveConfigPath(active, _countof(active)))
		return false;
	return CopyFileW(active, local, TRUE) != FALSE;
}

bool Config::DeleteLocalConfig() {
	wchar_t local[1024] = {};
	if (!local_config_path(local, _countof(local)))
		return false;
	return !PathFileExistsW(local) || DeleteFileW(local) != FALSE;
}

bool Config::Reload() {
	reset_config_defaults();
	return Load();
}

bool Config::Load() {
	wchar_t game_path[1024] = {};
	if (!GetModuleFileNameW(nullptr, game_path, _countof(game_path)))
		return false;
	wchar_t game_dir[1024] = {};
	wcscpy_s(game_dir, game_path);
	PathRemoveFileSpecW(game_dir);

	wchar_t global_config[1024] = {};
	if (global_config_path(global_config, _countof(global_config))) {
		load_config_file(global_config);
		Config::CheckForUpdates = GetPrivateProfileIntW(
			L"Imgui", L"CheckForUpdates", 1, global_config) != 0;
	}

	wchar_t game_config[1024] = {};
	wcscpy_s(game_config, game_dir);
	PathAppendW(game_config, config_name);
	if (PathFileExistsW(game_config))
		load_config_file(game_config);

	if (Config::Sleep != SleepType::Spin && Config::Sleep != SleepType::Vpatch)
		Config::Sleep = SleepType::Vpatch;
	if (Config::GameFPS < 60)
		Config::GameFPS = 60;
	if (X64Config::ReplayFastRate < 2)
		X64Config::ReplayFastRate = 2;
	else if (X64Config::ReplayFastRate > 64)
		X64Config::ReplayFastRate = 64;
	if (X64Config::ReplaySlowDiv < 2)
		X64Config::ReplaySlowDiv = 2;
	else if (X64Config::ReplaySlowDiv > 32)
		X64Config::ReplaySlowDiv = 32;
	Config::ReplaySkipFPS = Config::GameFPS * (int)X64Config::ReplayFastRate;
	Config::ReplaySlowFPS = Config::GameFPS / (int)X64Config::ReplaySlowDiv;
	if (Config::ReplaySlowFPS < 1)
		Config::ReplaySlowFPS = 1;
	if (Config::ShowOverlay < 0)
		Config::ShowOverlay = 0;
	else if (Config::ShowOverlay > 3)
		Config::ShowOverlay = 3;
	if ((int)Config::FullscreenRefreshRate < (int)TargetRefreshRate::Max)
		Config::FullscreenRefreshRate = TargetRefreshRate::Max;
	else if ((int)Config::FullscreenRefreshRate >
		(int)TargetRefreshRate::MultipleOfSixty)
		Config::FullscreenRefreshRate = TargetRefreshRate::MultipleOfSixty;
	static const TargetRefreshRate startup_rate = Config::FullscreenRefreshRate;
	StartupRefreshRate = startup_rate;
	if (Config::Language < 0 || Config::Language > 2)
		Config::Language = 0;
	Config::UseInGameImguiOverlay = Config::UseInGameImguiOverlay != FALSE;
	Config::ShowPatchAppliedMessage = Config::ShowPatchAppliedMessage != FALSE;
	Config::ShowInterpolationDiagnostics =
		Config::ShowInterpolationDiagnostics != FALSE;
	Config::DeveloperTextEditor = Config::DeveloperTextEditor != FALSE;
	if (Config::OverlayKey[0] == '\0')
		strcpy_s(Config::OverlayKey, "Ctrl+Shift+O");
	if (Config::DiagKey[0] == '\0')
		strcpy_s(Config::DiagKey, "I");
	if (X64Config::Interpolation < -1)
		X64Config::Interpolation = -1;
	else if (X64Config::Interpolation > 32)
		X64Config::Interpolation = 32;
	if (X64Config::InterpolationFPS > 0 &&
		X64Config::InterpolationFPS < 60) {
		X64Config::InterpolationFPS = 60;
	} else if (X64Config::InterpolationFPS > 1000) {
		X64Config::InterpolationFPS = 1000;
	}
	X64Config::InterpolateBulletsAndLasers =
		X64Config::InterpolateBulletsAndLasers != FALSE;
	X64Config::InterpolatePlayerBody =
		X64Config::InterpolatePlayerBody != FALSE;
	X64Config::InterpolatePlayerShots =
		X64Config::InterpolatePlayerShots != FALSE;
	X64Config::AllowTearing = X64Config::AllowTearing != FALSE;
	return true;
}
