#pragma once

// BOOL is used instead of bool just in case someone tries to load a non-bool value into something that's supposed to be a bool
#include <Windows.h>
#include "games.h"

enum TargetRefreshRate {
	Max,
	Sixty,
	MultipleOfSixty,
};

enum SleepType {
	Spin,
	Vpatch,
};

// See the README for documentation on these values
class Config {
public:
	static bool Load();
	static bool Reload();

	// The game folder's ini overrides the global one when it exists. The overlay writes back to
	// the file the patch loaded last, and these helpers use the same paths as Load().
	static bool GlobalConfigPath(wchar_t* path, size_t path_count);
	static bool LocalConfigPath(wchar_t* path, size_t path_count);
	static bool HasLocalConfig();
	static bool ActiveConfigPath(wchar_t* path, size_t path_count);
	static bool ResetGlobalConfig();
	static bool CreateLocalConfig();
	static bool DeleteLocalConfig();

	static int GameFPS;
	static BOOL ReplaySpeedControl;
	static int ReplaySkipFPS;
	static int ReplaySlowFPS;
	static UINT BltPrepareTime;
	static SleepType Sleep;
	static BOOL D3D9Ex;
	static TargetRefreshRate FullscreenRefreshRate;
	static TargetRefreshRate StartupRefreshRate;
	// Last-resort 4:3 composition for exclusive fullscreen when the driver or display cannot be
	// made to preserve the aspect ratio any other way. This noticeably reduces image quality.
	static BOOL ForceRatio43;
	// What the patch's overlay shows, as a sum of the two readouts it has:
	//   0  nothing (no overlay at all)
	//   1  the rate the frames are actually presented at ("144.0 fps"), which is the default
	//   2  the render time line ("0.65/2.00ms": how long the game's own part of the frame took, and
	//      what BltPrepareTime is set to - this is the line that setting is tuned with)
	//   3  both
	static int ShowOverlay;

	// In-game ImGui overlay (see imgui_overlay.cpp). Its own [Imgui] section sits at the top of the
	// ini:
	//   UseInGameImguiOverlay   0 turns the overlay off completely, leaving the game as it was
	//   ShowPatchAppliedMessage whether the "patch is running" hint is shown on startup
	//   OverlayKey / DiagKey    the hotkeys, written as text ("Ctrl+Shift+O", "I")
	//   Language                0 = Simplified Chinese, 1 = English, 2 = Japanese
	static BOOL UseInGameImguiOverlay;
	static BOOL ShowPatchAppliedMessage;
	static BOOL CheckForUpdates;
	// Whether the information tab shows the interpolation's current object counts. The counters
	// are always measured for the diagnostics; this only decides whether they are drawn.
	static BOOL ShowInterpolationDiagnostics;
	static char OverlayKey[64];
	static char DiagKey[64];
	static int Language;
	// Developer-only overlay text editor. Release builds compile the editor out; this key lets a
	// Developer build turn it off without rebuilding.
	static BOOL DeveloperTextEditor;
	static BOOL DebugConsole;
	static BOOL DebugWait;
	static BOOL FixTH07CherryBonusDisplay;

	// Whether the patch should keep a th10 replay save from adding each stage's frame count to the
	// one already in its stage header. The count is summed when a replay is written, and unlike the
	// packed length next to it, it is never cleared before the sum: saving the same run a second
	// time records twice the real count, a third time three times, and so on. The game reads each
	// stage up to that count, so playback runs past the end of the stage's real data into the next
	// stage's header and inputs, and stops reproducing the run from the end of the first stage.
	// The patch clears the count before the sum the way the length already is, so every save writes
	// the numbers the first one did. th11 and th12 keep a "saved once" flag on the replay manager
	// and skip the sum after the first save; th10 predates that flag.
	static BOOL FixTH10ReplayResave;

	static BOOL FixTH12ScoreDisplay;
	static BOOL FixPracModeReplayCrash;
	static BOOL FixInputGlitching;

	// Whether the game's sprite draw should keep the sprite's real (fractional) position instead of
	// rounding it to whole pixels before handing it to D3D as the world matrix's translation. That
	// rounding is why the extra presentations can move a sprite only from one pixel to the next: the
	// fractional positions they extrapolate to are thrown away again when the sprite is drawn.
	//
	// EoSD's version of this is AnmManager::Draw3D, which the round bullets, the player's shots and
	// whatever else an Anm script draws without SET_AUTO_ROTATE go through; text, the HUD, the
	// player and the rotating bullets use Draw2DRotated, Draw2D or Draw3DRotated and keep their alignment.
	// Later games are meant to take the same switch. Currently implemented for th06.
	static BOOL FixBulletPixelSnapping;

	// Whether the patch should replace the frame rate the game measures for itself, the way vpatch's
	// CalcFPS=1 does. Touhou 6 through 9.5 count their own draw passes and work their frame rate out of
	// them over half second windows, and the ratio of that to half a second of frames is the
	// "processing rate" the results screen shows and a replay records (0.00% is a run that never
	// fell behind). A window that a load or a scene change lands in reads as a slow one, and the run
	// carries that as lost frame rate from then on, which is why a run that spends any time between
	// stages shows a few percent where a run that doesn't shows none. vpatch's CalcFPS sidesteps
	// that measurement altogether; this does the same thing with the frame rate the limiter measures
	// for itself (see Limiter::CountGameFrame). vpatch's default is 1, so that is the default here.
	static BOOL CalcFPS;

	// Frame interpolation (motion smoothing). The value is read as text because it has more than
	// one form:
	//   0   = off
	//   1   = present at the display's own refresh rate, i.e. as many presentations a second as the
	//         display can show (the default; on a 144hz display 60fps logic is presented at 144)
	//   -1  = pick the largest whole multiple of the game's frame rate the display can show, which
	//         keeps the presentations evenly spaced (on a 144hz display 60fps logic gives 120)
	//   N   = present N times per game frame
	//   *R  = present at R frames per second no matter what the game's frame rate is (e.g. *144)
	// Interpolation holds the first four forms and InterpolationFPS holds the last one, so
	// InterpolationFPS takes priority when it is set. The per-game hooks stay installed while this
	// is zero, so the in-game settings can switch it on without restarting the game.
	static int Interpolation;
	static UINT InterpolationFPS;
	static int InterpolationMethod; // TH15 startup selection: 0 full redraw, 1 layer cache
	static bool JuNOwenInstalled;
	static void CheckJuNOwen();

	// Whether the ANM draw lists are indexed by layer instead of being rebuilt or scanned on every
	// draw. On th16 this also repairs the two linked-list crashes: the layer lists keep deleted VMs
	// until the next tick, and a parent can be freed before its children in the same tick.
	static BOOL BetterRenderPipeline;

	// Which parts the interpolation moves in the extra presentations. The master switch above must
	// also be on; these only choose between the things it can move.
	static BOOL InterpolatePlayerBody;
	static BOOL InterpolatePlayerShots;
	static BOOL InterpolateBulletsAndLasers;

	// Registered by thprac through oilp_set_renderer so combined GUI hooks can redraw
	// their cached frame during oilp's extra presentations.
	static void (*THPGuiUpdateFunc)();

	// Keep rendering (and presenting) while the game window isn't active, so the picture
	// doesn't freeze after alt-tabbing. Equivalent to vpatch's AlwaysBlt.
	// Only implemented for th06 and th07.
	static BOOL AlwaysBlt;
	static TouhouGame GameOverride;

	// Work around NVIDIA's broken Detours stub over dgVoodoo2's Direct3DCreate8 entry on some
	// Optimus systems. The workaround only matches the verified NVIDIA + dgVoodoo2 combination.
	static BOOL BypassNvidiaD3D8Detour;

	// [Window] section - same idea as vpatch's window mode support
	// Ask whether the game should run in fullscreen mode on boot, so the game's own
	// fullscreen setting doesn't have to be edited
	static BOOL AskWindowMode;
	// Whether the settings below should be applied while the game runs in window mode
	static BOOL WindowEnabled;
	// Position and size of the game's window, in pixels. CW_USEDEFAULT (0x80000000) lets
	// Windows pick the position, and a width or height of 0 keeps the game's own size
	static UINT WindowX;
	static UINT WindowY;
	static UINT WindowWidth;
	static UINT WindowHeight;
	// Whether the window keeps its title bar, and whether it's always on top
	static BOOL WindowTitleBar;
	static BOOL WindowAlwaysOnTop;
	// Keeps the taskbar out of the way while the game's window is the active one, without
	// holding the window above every other one the way WindowAlwaysOnTop does. 1 marks the
	// window as a fullscreen one for the shell, 2 holds it on top only while it's active
	// (see window_mode.cpp for what the two ways of doing that are)
	static int WindowCoverTaskbar;
};
