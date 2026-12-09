#include <Windows.h>
#include <shlwapi.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include "config.h"
#include "default_ini.h"

// Default config values
int Config::GameFPS = 60;
BOOL Config::ReplaySpeedControl = TRUE;
int Config::ReplaySkipFPS = 480;
int Config::ReplaySlowFPS = 30;
UINT Config::BltPrepareTime = 2;
SleepType Config::Sleep = SleepType::Vpatch;
BOOL Config::D3D9Ex = TRUE;
TargetRefreshRate Config::FullscreenRefreshRate = TargetRefreshRate::Max;
BOOL Config::ForceRatio43 = FALSE;
int Config::ShowOverlay = 1;
BOOL Config::UseInGameImguiOverlay = TRUE;
BOOL Config::ShowPatchAppliedMessage = TRUE;
BOOL Config::ShowInterpolationDiagnostics = FALSE;
char Config::OverlayKey[64] = "Ctrl+Shift+O";
char Config::DiagKey[64] = "I";
int Config::Language = 0;
#ifdef OILP_UI_TEXT_EDITOR
BOOL Config::DeveloperTextEditor = TRUE;
#else
BOOL Config::DeveloperTextEditor = FALSE;
#endif
BOOL Config::DebugConsole = FALSE;
BOOL Config::DebugWait = FALSE;
BOOL Config::FixTH07CherryBonusDisplay = TRUE;
BOOL Config::FixTH10ReplayResave = TRUE;
BOOL Config::FixTH12ScoreDisplay = TRUE;
BOOL Config::FixPracModeReplayCrash = TRUE;
BOOL Config::FixInputGlitching = TRUE;
BOOL Config::FixBulletPixelSnapping = TRUE;
BOOL Config::CalcFPS = TRUE;
int Config::Interpolation = 1;
UINT Config::InterpolationFPS = 0;
BOOL Config::BetterRenderPipeline = TRUE;
BOOL Config::InterpolatePlayerBody = TRUE;
BOOL Config::InterpolatePlayerShots = TRUE;
BOOL Config::InterpolateBulletsAndLasers = TRUE;
void (*Config::THPGuiUpdateFunc)() = nullptr;
BOOL Config::AlwaysBlt = TRUE;
TouhouGame Config::GameOverride = TouhouGame::Unknown;
BOOL Config::BypassNvidiaD3D8Detour = FALSE;
BOOL Config::AskWindowMode = FALSE;
BOOL Config::WindowEnabled = FALSE;
UINT Config::WindowX = CW_USEDEFAULT;
UINT Config::WindowY = CW_USEDEFAULT;
UINT Config::WindowWidth = 640;
UINT Config::WindowHeight = 480;
BOOL Config::WindowTitleBar = TRUE;
BOOL Config::WindowAlwaysOnTop = FALSE;
int Config::WindowCoverTaskbar = 0;

// The file written to %APPDATA%\ShanghaiAlice\oilp_custom\openinputlagpatch.ini the first time the
// patch runs. It has the same keys and defaults as the shipped openinputlagpatch.ini; the README
// documents what each one means. A game folder's own openinputlagpatch.ini is loaded afterwards and
// overrides any key it contains.
static const char default_global_ini[] =
    "; OpenInputLagPatch global settings.\r\n"
    "; This file is read before the game folder's openinputlagpatch.ini.\r\n"
    "; If the game folder has its own openinputlagpatch.ini, that file overrides these values.\r\n"
    "\r\n"
    "; In-game overlay: 0 turns it off completely, 1 shows the settings window (Ctrl+Shift+O).\r\n"
    "; The overlay switch takes effect after a restart.\r\n"
    "; OverlayKey/DiagKey are hotkeys written as text; Language is 0 (Simplified Chinese), 1 (English), 2 (Japanese).\r\n"
    "[Imgui]\r\n"
    "UseInGameImguiOverlay = 1\r\n"
    "ShowPatchAppliedMessage = 1\r\n"
    "ShowInterpolationDiagnostics = 0\r\n"
    "OverlayKey = Ctrl+Shift+O\r\n"
    "DiagKey = I\r\n"
    "Language = 0\r\n"
    "\r\n"
    "[Rendering]\r\n"
    "BetterRenderPipeline = 1\r\n"
    "FixBulletPixelSnapping = 1\r\n"
    "Interpolation = 1\r\n"
    "    PlayerBody = 1\r\n"
    "    PlayerShots = 1\r\n"
    "    BulletsAndLasers = 1\r\n"
    "\r\n"
    "[Option]\r\n"
    "GameFPS = 60\r\n"
    "ReplaySpeedControl = 1\r\n"
    "ReplaySkipFPS = 480\r\n"
    "ReplaySlowFPS = 30\r\n"
    "BltPrepareTime = 2\r\n"
    "Sleep = 1\r\n"
    "D3D9Ex = 1\r\n"
    "FullscreenRefreshRate = 0\r\n"
    "ForceRatio_4_3 = 0\r\n"
    "ShowOverlay = 1\r\n"
    "DebugConsole = 0\r\n"
    "DebugWait = 0\r\n"
    "FixTH07Cherry&BonusDisplay = 1\r\n"
    "FixTH10ReplayResave = 1\r\n"
    "FixTH12ScoreDisplay = 1\r\n"
    "FixPracModeReplayCrash = 1\r\n"
    "FixInputGlitching = 1\r\n"
    "CalcFPS = 1\r\n"
    "AlwaysBlt = 1\r\n"
    "GameOverride = -1\r\n"
    "\r\n"
    "[Window]\r\n"
    "AskWindowMode = 0\r\n"
    "enabled = 0\r\n"
    "X = 2147483648\r\n"
    "Y = 2147483648\r\n"
    "Width = 640\r\n"
    "Height = 480\r\n"
    "TitleBar = 1\r\n"
    "AlwaysOnTop = 0\r\n"
    "CoverTaskbar = 0\r\n"
    "\r\n"
    "[Experimental]\r\n"
    "BypassNvidiaD3D8Detour = 0\r\n";
// Writes the reference ini to a path. The resource keeps the full bilingual comments; the static
// copy is the fallback for a build without the resource.
static bool write_default_global_config(const wchar_t* path, DWORD creation) {
    HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, nullptr, creation, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;

    bool wrote = false;
    // FindResource with NULL searches the executable, not this DLL. Get the module that owns this
    // code so the embedded reference ini is found.
    HMODULE module = NULL;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        (LPCWSTR)&write_default_global_config, &module);
    HRSRC resource = module != NULL
                         ? FindResourceW(module, MAKEINTRESOURCEW(IDR_DEFAULT_INI), RT_RCDATA)
                         : NULL;
    if (resource != NULL) {
        DWORD size = SizeofResource(module, resource);
        HGLOBAL loaded = LoadResource(module, resource);
        const void* data = loaded != NULL ? LockResource(loaded) : nullptr;
        if (data != nullptr && size != 0) {
            DWORD written = 0;
            wrote = WriteFile(file, data, size, &written, nullptr) && written == size;
        }
    }
    if (!wrote) {
        const DWORD size = (DWORD)strlen(default_global_ini);
        DWORD written = 0;
        wrote = WriteFile(file, default_global_ini, size, &written, nullptr) && written == size;
    }
    CloseHandle(file);
    return wrote;
}

// Builds the global path and creates the file with the defaults if this is the first run.
static bool ensure_global_config(wchar_t* path, size_t path_count) {
    wchar_t appdata[MAX_PATH] = {};
    DWORD length = GetEnvironmentVariableW(L"APPDATA", appdata, _countof(appdata));
    if (length == 0 || length >= _countof(appdata))
        return false;

    wchar_t directory[MAX_PATH] = {};
    wcscpy_s(directory, appdata);
    PathAppendW(directory, L"ShanghaiAlice");
    CreateDirectoryW(directory, nullptr);
    PathAppendW(directory, L"oilp_custom");
    CreateDirectoryW(directory, nullptr);

    wcscpy_s(path, path_count, directory);
    PathAppendW(path, L"openinputlagpatch.ini");

    if (PathFileExistsW(path))
        return true;
    if (write_default_global_config(path, CREATE_NEW))
        return true;
    return PathFileExistsW(path) != FALSE;
}

bool Config::GlobalConfigPath(wchar_t* path, size_t path_count) {
    return ensure_global_config(path, path_count);
}

bool Config::LocalConfigPath(wchar_t* path, size_t path_count) {
    if (path == nullptr || path_count == 0 || !GetModuleFileNameW(nullptr, path, (DWORD)path_count))
        return false;
    PathRemoveFileSpecW(path);
    PathAppendW(path, L"openinputlagpatch.ini");
    return true;
}

bool Config::HasLocalConfig() {
    wchar_t path[1024] = {};
    return LocalConfigPath(path, _countof(path)) && PathFileExistsW(path);
}

bool Config::ActiveConfigPath(wchar_t* path, size_t path_count) {
    if (HasLocalConfig())
        return LocalConfigPath(path, path_count);
    return GlobalConfigPath(path, path_count);
}

bool Config::ResetGlobalConfig() {
    wchar_t path[1024] = {};
    if (!GlobalConfigPath(path, _countof(path)))
        return false;
    return write_default_global_config(path, CREATE_ALWAYS);
}

// A file written before the overlay existed, or one an earlier build appended the section to the
// end of, gets the [Imgui] section in front of every other one, written the same way as the rest
// of the file.
static void ensure_imgui_section(const wchar_t* path) {
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return;
    DWORD size = GetFileSize(file, nullptr);
    if (size == INVALID_FILE_SIZE || size > 1024 * 1024) {
        CloseHandle(file);
        return;
    }
    char* content = (char*)malloc(size + 1);
    if (content == nullptr) {
        CloseHandle(file);
        return;
    }
    DWORD read = 0;
    const bool read_ok = ReadFile(file, content, size, &read, nullptr) != FALSE;
    CloseHandle(file);
    if (!read_ok) {
        free(content);
        return;
    }
    content[read] = '\0';

    static const char imgui_section[] =
        "; In-game overlay: 0 turns it off completely, 1 shows the settings window (Ctrl+Shift+O).\r\n"
        "; The overlay switch takes effect after a restart.\r\n"
        "; OverlayKey/DiagKey are hotkeys written as text; Language is 0 (Simplified Chinese), 1 (English), 2 (Japanese).\r\n"
        "[Imgui]\r\n"
        "UseInGameImguiOverlay = 1\r\n"
        "ShowPatchAppliedMessage = 1\r\n"
        "ShowInterpolationDiagnostics = 0\r\n"
        "OverlayKey = Ctrl+Shift+O\r\n"
        "DiagKey = I\r\n"
        "Language = 0\r\n"
        "\r\n";

    std::string text(content, read);
    free(content);

    size_t imgui_pos = text.find("[Imgui]");
    const size_t first_section = text.find('[');
    if (imgui_pos != std::string::npos && imgui_pos == first_section)
        return;   // Already the first section

    if (imgui_pos != std::string::npos) {
        // Drop the one at the wrong place (the end of the file, usually)
        size_t imgui_end = text.find('[', imgui_pos + 1);
        if (imgui_end == std::string::npos)
            imgui_end = text.size();
        text.erase(imgui_pos, imgui_end - imgui_pos);
    }

    size_t insert_at = text.find('[');
    if (insert_at == std::string::npos)
        insert_at = text.size();
    text.insert(insert_at, imgui_section);

    HANDLE out = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (out == INVALID_HANDLE_VALUE)
        return;
    DWORD written = 0;
    WriteFile(out, text.c_str(), (DWORD)text.size(), &written, nullptr);
    CloseHandle(out);
}

// Helper macro for loading a specific setting value
#define LOAD_SETTING(x) Config::x = (decltype(Config::x))GetPrivateProfileInt(TEXT("Option"), TEXT(#x), (int)Config::x, config_path)
// Same as LOAD_SETTING, but for the [Window] section (the keys don't match the field names)
#define LOAD_WINDOW_SETTING(x, key) Config::x = (decltype(Config::x))GetPrivateProfileInt(TEXT("Window"), TEXT(key), (int)Config::x, config_path)
// The draw-side settings live in [Rendering]. That section used to be called [Interpolation], and a
// file that still has the old name keeps working: the new one is read first and the old one is the
// fallback. Absent from both, the value the previous file (or the defaults) left stays.
static int rendering_setting(const wchar_t* key, int current, const wchar_t* config_path) {
	int value = (int)GetPrivateProfileInt(TEXT("Rendering"), key, INT_MIN, config_path);
	if (value != INT_MIN)
		return value;
	return (int)GetPrivateProfileInt(TEXT("Interpolation"), key, current, config_path);
}
#define LOAD_RENDERING_SETTING(x, key)                                                                                 \
	Config::x = (decltype(Config::x))rendering_setting(TEXT(key), (int)Config::x, config_path)
// Same as LOAD_SETTING, but for the [Experimental] section.
#define LOAD_EXPERIMENTAL_SETTING(x, key) Config::x = (decltype(Config::x))GetPrivateProfileInt(TEXT("Experimental"), TEXT(key), (int)Config::x, config_path)

// Loads one ini file over the current values. Missing keys keep the value the previous file (or the
// defaults) left, so the global file can be loaded first and the game folder's file overrides only
// the keys it actually contains.
static void load_config_file(const wchar_t* config_path) {
	// Load the config
	LOAD_SETTING(GameFPS);
	LOAD_SETTING(ReplaySpeedControl);
	LOAD_SETTING(ReplaySkipFPS);
	LOAD_SETTING(ReplaySlowFPS);
	LOAD_SETTING(BltPrepareTime);
	LOAD_SETTING(Sleep);
	LOAD_SETTING(D3D9Ex);
	LOAD_SETTING(FullscreenRefreshRate);
	Config::ForceRatio43 = (BOOL)GetPrivateProfileInt(
		TEXT("Option"), TEXT("ForceRatio_4_3"), (int)Config::ForceRatio43, config_path);
	LOAD_SETTING(ShowOverlay);
	LOAD_SETTING(DebugConsole);
	LOAD_SETTING(DebugWait);
	Config::FixTH07CherryBonusDisplay = (BOOL)GetPrivateProfileInt(
		TEXT("Option"), TEXT("FixTH07Cherry&BonusDisplay"),
		(int)Config::FixTH07CherryBonusDisplay, config_path);
	LOAD_SETTING(FixTH10ReplayResave);
	LOAD_SETTING(FixTH12ScoreDisplay);
	LOAD_SETTING(FixPracModeReplayCrash);
	LOAD_SETTING(FixInputGlitching);
	{
		// Moved from [Option] to [Rendering]; the old spot is still read for files that have it there
		int value = rendering_setting(TEXT("FixBulletPixelSnapping"), INT_MIN, config_path);
		if (value == INT_MIN)
			value = (int)GetPrivateProfileInt(TEXT("Option"), TEXT("FixBulletPixelSnapping"),
				(int)Config::FixBulletPixelSnapping, config_path);
		Config::FixBulletPixelSnapping = (BOOL)value;
	}
	LOAD_SETTING(CalcFPS);
	// Interpolation is read as text below, it has more than one form
	LOAD_SETTING(AlwaysBlt);
	LOAD_SETTING(GameOverride);
	LOAD_RENDERING_SETTING(BetterRenderPipeline, "BetterRenderPipeline");

	// The in-game overlay's own section. It sits at the top of the file, and its keys are read as
	// text where they can be (the hotkeys are written the way they are shown).
	Config::UseInGameImguiOverlay = (BOOL)GetPrivateProfileInt(
		TEXT("Imgui"), TEXT("UseInGameImguiOverlay"), (int)Config::UseInGameImguiOverlay, config_path);
	Config::ShowPatchAppliedMessage = (BOOL)GetPrivateProfileInt(
		TEXT("Imgui"), TEXT("ShowPatchAppliedMessage"), (int)Config::ShowPatchAppliedMessage, config_path);
	Config::ShowInterpolationDiagnostics = (BOOL)GetPrivateProfileInt(
		TEXT("Imgui"), TEXT("ShowInterpolationDiagnostics"),
		(int)Config::ShowInterpolationDiagnostics, config_path);
	Config::Language = (int)GetPrivateProfileInt(
		TEXT("Imgui"), TEXT("Language"), Config::Language, config_path);
	Config::DeveloperTextEditor = (BOOL)GetPrivateProfileInt(
		TEXT("Developer"), TEXT("TextEditor"), (int)Config::DeveloperTextEditor, config_path);
	{
		wchar_t value[64] = {};
		GetPrivateProfileStringW(TEXT("Imgui"), TEXT("OverlayKey"), L"", value, 64, config_path);
		if (value[0] != L'\0')
			WideCharToMultiByte(CP_UTF8, 0, value, -1, Config::OverlayKey, 64, nullptr, nullptr);
		GetPrivateProfileStringW(TEXT("Imgui"), TEXT("DiagKey"), L"", value, 64, config_path);
		if (value[0] != L'\0')
			WideCharToMultiByte(CP_UTF8, 0, value, -1, Config::DiagKey, 64, nullptr, nullptr);
	}

	// Load the [Window] section
	LOAD_WINDOW_SETTING(AskWindowMode, "AskWindowMode");
	LOAD_WINDOW_SETTING(WindowEnabled, "enabled");
	LOAD_WINDOW_SETTING(WindowX, "X");
	LOAD_WINDOW_SETTING(WindowY, "Y");
	LOAD_WINDOW_SETTING(WindowWidth, "Width");
	LOAD_WINDOW_SETTING(WindowHeight, "Height");
	LOAD_WINDOW_SETTING(WindowTitleBar, "TitleBar");
	LOAD_WINDOW_SETTING(WindowAlwaysOnTop, "AlwaysOnTop");
	LOAD_WINDOW_SETTING(WindowCoverTaskbar, "CoverTaskbar");

	// Frame interpolation: "0", "1", "-1", a multiplier, or "*<frame rate>"
	{
		wchar_t value[64] = {};
		GetPrivateProfileStringW(TEXT("Rendering"), TEXT("Interpolation"), L"\x1", value, 64, config_path);
		// Files written before the section was renamed keep it in [Interpolation]; the oldest ones
		// kept the master switch in [Option].
		if (wcscmp(value, L"\x1") == 0)
			GetPrivateProfileStringW(TEXT("Interpolation"), TEXT("Interpolation"), L"\x1", value, 64, config_path);
		if (wcscmp(value, L"\x1") == 0)
			GetPrivateProfileStringW(TEXT("Option"), TEXT("Interpolation"), L"\x1", value, 64, config_path);
		// The sentinel means this file has no Interpolation key: keep what the previous file set.
		if (wcscmp(value, L"\x1") != 0) {
			if (value[0] == L'*') {
				Config::InterpolationFPS = (UINT)_wtoi(value + 1);
				Config::Interpolation = 0;
			} else {
				Config::Interpolation = _wtoi(value);
				Config::InterpolationFPS = 0;
			}
		}

		if (Config::Interpolation < -1)
			Config::Interpolation = -1;
		if (Config::InterpolationFPS > 0 && Config::InterpolationFPS < 60)
			Config::InterpolationFPS = 60;
	}

	LOAD_RENDERING_SETTING(InterpolatePlayerBody, "PlayerBody");
	LOAD_RENDERING_SETTING(InterpolatePlayerShots, "PlayerShots");
	LOAD_RENDERING_SETTING(InterpolateBulletsAndLasers, "BulletsAndLasers");

	LOAD_EXPERIMENTAL_SETTING(BypassNvidiaD3D8Detour, "BypassNvidiaD3D8Detour");
}

static void reset_config_defaults() {
	Config::GameFPS = 60;
	Config::ReplaySpeedControl = TRUE;
	Config::ReplaySkipFPS = 480;
	Config::ReplaySlowFPS = 30;
	Config::BltPrepareTime = 2;
	Config::Sleep = SleepType::Vpatch;
	Config::D3D9Ex = TRUE;
	Config::FullscreenRefreshRate = TargetRefreshRate::Max;
	Config::ForceRatio43 = FALSE;
	Config::ShowOverlay = 1;
	Config::UseInGameImguiOverlay = TRUE;
	Config::ShowPatchAppliedMessage = TRUE;
	Config::ShowInterpolationDiagnostics = FALSE;
	strcpy_s(Config::OverlayKey, "Ctrl+Shift+O");
	strcpy_s(Config::DiagKey, "I");
	Config::Language = 0;
#ifdef OILP_UI_TEXT_EDITOR
	Config::DeveloperTextEditor = TRUE;
#else
	Config::DeveloperTextEditor = FALSE;
#endif
	Config::DebugConsole = FALSE;
	Config::DebugWait = FALSE;
	Config::FixTH07CherryBonusDisplay = TRUE;
	Config::FixTH10ReplayResave = TRUE;
	Config::FixTH12ScoreDisplay = TRUE;
	Config::FixPracModeReplayCrash = TRUE;
	Config::FixInputGlitching = TRUE;
	Config::FixBulletPixelSnapping = TRUE;
	Config::CalcFPS = TRUE;
	Config::Interpolation = 1;
	Config::InterpolationFPS = 0;
	Config::BetterRenderPipeline = TRUE;
	Config::InterpolatePlayerBody = TRUE;
	Config::InterpolatePlayerShots = TRUE;
	Config::InterpolateBulletsAndLasers = TRUE;
	Config::AlwaysBlt = TRUE;
	Config::GameOverride = TouhouGame::Unknown;
	Config::BypassNvidiaD3D8Detour = FALSE;
	Config::AskWindowMode = FALSE;
	Config::WindowEnabled = FALSE;
	Config::WindowX = CW_USEDEFAULT;
	Config::WindowY = CW_USEDEFAULT;
	Config::WindowWidth = 640;
	Config::WindowHeight = 480;
	Config::WindowTitleBar = TRUE;
	Config::WindowAlwaysOnTop = FALSE;
	Config::WindowCoverTaskbar = 0;
}

bool Config::Load() {
	// The game's own folder is both where its optional ini lives and where Ju.N.Owen would be.
	wchar_t game_dir[1024] = {};
	if (!GetModuleFileNameW(NULL, game_dir, MAX_PATH))
		return false;
	PathRemoveFileSpecW(game_dir);

	wchar_t game_config[1024] = {};

	// Global settings first, then the game folder's file overrides the keys it contains.
	wchar_t global_config[1024] = {};
	const bool global_loaded =
		ensure_global_config(global_config, _countof(global_config));
	if (global_loaded) {
		ensure_imgui_section(global_config);
		load_config_file(global_config);
	}
	const bool game_loaded =
		LocalConfigPath(game_config, _countof(game_config)) && PathFileExistsW(game_config);
	if (game_loaded)
		load_config_file(game_config);

	// Ju.N.Owen (th19's netplay tool) is loaded from modules\th19_junowen.dll by its d3d9.dll. Netplay
	// keeps both sides in step frame by frame, and the extra presentations only add work to every
	// frame, so the interpolation is forced off whenever it's installed.
	wchar_t junowen_path[1024] = {};
	wcscpy_s(junowen_path, game_dir);
	PathAppendW(junowen_path, L"modules\\th19_junowen.dll");
	if ((Config::Interpolation || Config::InterpolationFPS) && PathFileExistsW(junowen_path)) {
		Config::Interpolation = 0;
		Config::InterpolationFPS = 0;
	}

	// Validate options
	if (Config::GameFPS < 60)
		Config::GameFPS = 60;
	if (Config::ReplaySkipFPS <= 0)
		Config::ReplaySkipFPS = 480;
	if (Config::ReplaySlowFPS <= 0)
		Config::ReplaySlowFPS = 30;
	// Read as signed first: a negative value in the ini wraps around when it is stored into the
	// unsigned key, so it has to be caught before the range is applied, not clamped from the top.
	if ((int)Config::BltPrepareTime < 0)
		Config::BltPrepareTime = 2;
	else if (Config::BltPrepareTime > 16)
		Config::BltPrepareTime = 16;
	if ((int)Config::Sleep > (int)SleepType::Vpatch)
		Config::Sleep = SleepType::Vpatch;
	if ((int)Config::FullscreenRefreshRate > (int)TargetRefreshRate::MultipleOfSixty)
		Config::FullscreenRefreshRate = TargetRefreshRate::MultipleOfSixty;
	if ((int)Config::GameOverride < (int)TouhouGame::Unknown || (int)Config::GameOverride >= (int)TouhouGame::MaxValue)
		Config::GameOverride = TouhouGame::Unknown;
	if (Config::ShowOverlay < 0)
		Config::ShowOverlay = 0;
	else if (Config::ShowOverlay > 3)
		Config::ShowOverlay = 3;
	if (Config::Language < 0 || Config::Language > 2)
		Config::Language = 0;

	return true;
}

bool Config::Reload() {
	reset_config_defaults();
	return Load();
}

bool Config::CreateLocalConfig() {
	wchar_t local[1024] = {};
	wchar_t active[1024] = {};
	if (!LocalConfigPath(local, _countof(local)) || PathFileExistsW(local))
		return true;
	if (!ActiveConfigPath(active, _countof(active)))
		return false;
	return CopyFileW(active, local, TRUE) != FALSE;
}

bool Config::DeleteLocalConfig() {
	wchar_t local[1024] = {};
	if (!LocalConfigPath(local, _countof(local)))
		return false;
	if (!PathFileExistsW(local))
		return true;
	return DeleteFileW(local) != FALSE;
}

#undef LOAD_SETTING
#undef LOAD_WINDOW_SETTING
#undef LOAD_RENDERING_SETTING
#undef LOAD_EXPERIMENTAL_SETTING
