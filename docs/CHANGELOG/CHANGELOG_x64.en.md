# x64 Changelog

[简体中文](CHANGELOG_x64.zh-CN.md) | English | [日本語](CHANGELOG_x64.ja.md)

This file records features and changes on the standalone x64 branch. It is maintained separately
from the changelogs for the x86 games.

## 2027-01-01

### Added

- **Show the OILP patch version in the ImGui information tab** (`d1b9c29`)

  The version at the top of the tab identifies the DLL the game loaded. Developer and Debug builds also show the short Git commit ID. A seven-character fingerprint distinguishes builds with different uncommitted source changes on the same commit. Release builds show only the release version.

- **Check for new GitHub releases in the background at startup** (`56e4a15`)

  A pale yellow notice appears in the lower right for five seconds after the startup notice ends. If the startup notice is off, the update appears as soon as it is detected. The information tab also shows the latest version next to the installed version.

  All x86 and x64 games share the result of a successful check for 24 hours. To opt out, turn off “Check for updates” in ImGui or set `CheckForUpdates = 0` under `[Imgui]` in the global `openinputlagpatch_x64.ini` file, then restart the game. Downloads and installation are still manual.

### Changed

- **Predict the time needed for the next extra frame from measured draw times** (`69736b8`)

  An asymmetric exponential moving average raises the time estimate quickly as load increases and lowers it gradually as load falls. The patch updates the estimate after each extra frame and checks the time available before and after waiting. If drawing would delay the next game update, it skips the remaining extra frames for that cycle.

  th06c and th06nc check whether the first extra frame will fit before saving the scene state. th06c also sets aside time to restore that state once at the end of the cycle.

## 2026-12-23

### Added

- **Added support for th06nc v1.09** (`ad31385`)

  The loader and patch now recognize th06nc v1.09 automatically, and ImGui displays the version number. The hook locations, game state layout and replay format match v1.08, so both versions share the same address table, frame interpolation, frame limiter and replay controls. Version 1.09 has been tested in-game. This update adds no new thprac integration.

- **Added support for th06c v1.03b alongside v1.03a** (`66c8798`)

  Both builds report the same internal version number, but some functions and game state data moved in v1.03b. The loader and patch identify each build automatically and select the corresponding address table. Both builds share the same frame interpolation, frame limiting and replay controls. Both have been tested in-game. Other builds remain unverified.

## 2026-12-21

### Changed

- **Shared interpolation scheduling, motion calculations and state snapshots between th06c and th06nc** (`928567e`)

  To keep the two games in sync as the code evolves, scheduling now runs independently of the D3D11 redraw routine. Both games share sprite motion sampling, player shot slot reuse detection, enemy bullet extrapolation and snapshot copying. Each game retains its own movement thresholds, state restoration timing and replay slow motion behavior.

  Diagnostics now report planned extra frames, completed draws and frames skipped due to deadlines separately. A completed draw means the draw callback reported success. It does not confirm that the frame reached the display.

## 2026-12-14

### Changed

- **Shared D3D11 interpolation scheduling and full redraw entry point for th06c and th06nc** (`698df69`)
  The patch selects the draw routine at startup. Both games share calculations for the number of extra frames, their spacing and the latest start time. th06c checks the time budget before copying state and restores it after the batch. th06nc checks the logic state and restores modified regions after each extra frame is presented. Both games still use Method A only. Replay slow motion continues to skip logic updates.

## 2026-12-13

### Fixed

- **Fix background restoration in th06c and reduce copying when interpolation is off** (`c64a645`)

  Restoring the entire background manager overwrote the live pointer before the patch could detect a replacement. The patch now checks the animation array address and count, plus the fade and transition objects, before restoring state. With interpolation off, normal play skips snapshots. Slow replays save only the drawing state needed for skipped updates.

- **Stop bullets jumping ahead and back in slow th06nc replays and restore native fast-forward on request** (`c64a645`)

  Both games still slow replays by skipping logic updates according to the selected divisor. Extra frames repeat the current state with motion prediction suspended. Turning off `ReplaySpeedControl` restores native 8× fast-forward and disables the patch's slowdown. Turning it back on restores the custom multiplier.

- **Check the th06nc frame limiter handoff and the time left for extra frames** (`c64a645`)

  th06nc disables the native limiter only after the patch takes over the render entry point. Incomplete transition tracking or presentation hooks disable interpolation. Both games check the time budget again after waiting and skip extra frames that would finish too late.

- **Correct th06nc v1.08 movement at screen edges and coordinate restoration during time stops** (`bdcdda7`)

  The old bounds read as zero, allowing projection past the play area. Switching between current gameplay and legacy replays now selects the player and its bounds together. Diagnostics and prediction use the same values. Projection stops during time stops, and only coordinates changed for an extra frame are restored.

- **Fix th06c input prediction, target frame rate and timing of extra frames** (`bdcdda7`)

  The previous frame's movement lagged behind starts, stops and reversals. th06c now shares movement calculations with th06nc. During play it samples input again and restores button history. Replays use recorded input for the next logic frame. Time stops suspend player prediction.

  Refresh tracking uses the monitor's actual rate. The time budget starts at the beginning of the logic frame and includes normal rendering. A second deadline check after waiting skips extra frames that would arrive too late.

- **Fix executable detection, hotkey inheritance and replay speed after configuration changes** (`bdcdda7`)

  The loader accepts only 64-bit executables to avoid selecting a 32-bit game with the same name. Hotkey capture and parsing agree on arrows, keypad keys, punctuation and combinations. Missing local hotkeys inherit global values. Switching configurations reapplies the replay speed. Invalid `Sleep` values select the Vpatch limiter.

- **Use the game window's monitor and indicate when fullscreen settings apply** (`bdcdda7`)

  Refresh tracking follows the game window, and exclusive fullscreen uses the corresponding output. The menu marks fullscreen refresh rate changes as requiring a restart. Reloading settings preserves the rate selected at startup.

  Fractional frame pacing is unchanged. Unrecognized th06nc versions still trigger a warning.

## 2026-12-11

### Fixed

- **th06nc v1.08 interpolation gating, old replays, time stop, transitions and state restoration** (`db6e114`)

  `0x48E66C` in v1.08 is a pause/menu state machine rather than a standalone time-stop byte, and
  a normal replay can pass through the value 1. Object projection is now blocked only when the game
  mode is not gameplay, the state is `>=2`, or the current or legacy simulation's real time-stop
  byte is nonzero. A pre-v1.08 replay switches enemy bullets, lasers and player state to the v10F
  simulation group; the logic-state snapshot covers the current group, legacy group, scene and
  HUD. The real code-cave gate at the 3/4/5 Render Task exits now skips extra presentations during
  a transition. Diagnostics add `replay version`, pause/menu state and `time-stop`. Confirmed in
  game for current and old replays, time stop, pause/menu, transitions, heavy scenes, v1.07a/v1.07b
  regression and the Release build.

## 2026-12-10

### Added

- **x64 now supports th06nc v1.08** (`54f2d62`)

  Added the v1.08 SHA-256, filename fallback, address table and patch entry, connecting Update,
  Render, Present, replay speed control, object interpolation, ImGui and diagnostics. The x64
  detours now preserve RAX so the HUD task prologue no longer crashes. v1.08 replay slowdown no
  longer treats the normal demo/game-state flag as a block, the native replay indicator shows
  `/N`, and slow playback no longer leaves the fast-forward blinking dots behind. The thprac
  v1.08 addresses remain reserved as zero; the v1.07 Shift and far-trigger globals are not reused.
  Confirmed in game.

- **The information tab shows the current game, version and whether it is original** (`93c3543`)

  The top of the information tab in th06nc and th06c now shows entries such as
  `TH06NC v1.07a [Original]` or `TH06C [Modified]`. `[Original]` requires an exact SHA-256 match;
  filename fallbacks are shown as `[Modified]`. The Chinese, English and Japanese text are
  synchronized. Confirmed in game.

### Fixed

- **The Developer text editor no longer maps its input into the game** (`8820fb1`)

  The x64 runtime previously handled only a DirectInput keyboard device, while th06nc and th06c
  read their input through their own input update/task paths. While the editor is open, the patch
  now clears the returned input, saved physical input and game input state for v1.07a, v1.07b and
  th06c, so typing in the editor cannot trigger game actions. Confirmed in game.

### Changed

- **th06nc version labels synchronized to v1.07a/v1.07b** (`37cc777`)

  The official replay UI labels the older executables as v1.07, while the current update is v1.08.
  Filename recognition, menu/diagnostic labels and version strings now use `v1.07a` and `v1.07b`;
  the old `v1.03a` and `v1.03b` names are no longer used.

## 2026-12-09

### Added

- **x64 replay interpolation for the player body and options** (`13cc303`)

  th06nc and th06c now read the replay input record for the current logic frame and use it to
  predict player movement instead of relying on the live keyboard state. th06nc uses the recorded
  input for the player-body prediction; th06c keeps the measured path during normal play,
  derives the replay body step from the character speed fields, focus state and playfield bounds,
  and applies the same correction to both options. Fast-forward and replay slowdown still skip
  this path to avoid mismatched positions when logic frames are skipped.

### Unconfirmed

- **Added x64 interpolation diagnostics** (`81b6124`)

  `[Imgui]` now has `ShowInterpolationDiagnostics`, disabled by default. When enabled, the
  information tab in th06nc and th06c shows the current interpolation object counts and average
  extra frames per logic frame, split into the player body, options, player shots, enemy bullets
  and lasers. The diagnostic display has not yet been confirmed in game.

## 2026-12-07

### Added

- **x64 now supports th06c (Touhou 6: the Embodiment of Scarlet Devil, original edition)** (`36b35e9`)

  The x64 runtime now recognises th06c by SHA-256 and filename and has its own patch entry,
  interpolation, replay speed controls, ImGui, diagnostics and crash reporting. The th06c code
  lives in the x64 project and does not compile x86 sources.

- **Added the x64 `FullscreenRefreshRate` setting** (`36b35e9`)

  The `[Option]` section and ImGui now expose a fullscreen refresh-rate setting: `0` follows the
  display's current refresh rate, `1` forces 60Hz, and `2` selects the highest multiple of 60
  available at that resolution. It only affects exclusive fullscreen.

### Fixed

- **Improved D3D11 swap-chain and resolution-change stability** (`36b35e9`)

  A newly created swap chain is validated before DxLib receives it. `ResizeBuffers` preserves
  `ALLOW_TEARING` and, on failure, releases the patch's references and retries once. Before a
  screen-mode change, the patch releases its swap-chain, ImGui and overlay device resources,
  reducing the chance of touching D3D11 or DXGI after they begin unloading during a rebuild or
  shutdown.

- **Fixed relaunching immediately after the game exits** (`36b35e9`)

  When the loader finds an old game process without a visible window, it waits for that process
  to exit before starting a new instance. The DLL now cleans up through `ExitProcess` and
  `FreeLibrary`, and crash reports include the process ID and graphics-module state.

## 2026-12-06

### Fixed

- **Fixed th06nc v1.07b replay slowdown, the `/N` readout and ImGui after thprac is applied late** (`f691356`)

  v1.07b overwrites its input state with replay data, so the old slowdown test could not see the
  physical focus key. The patch now saves the physical action mask after the input task and
  triggers slowdown from the Focus action; v1.07a performs the same Focus mirror after its input
  update. The `/N` readout now draws after the HUD task at `0x3E600`. `ToolStateX64` waits until
  thprac actually owns `ON_TICK_CALL` before discovering its UI state, so injecting thprac during
  a replay no longer ends the search early and leaves ImGui missing after returning to the menu.

- **Fixed Flip Discard and AllowTearing on th06nc v1.07b** (`f691356`)

  v1.07b actually uses the Factory2 `CreateSwapChainForHwnd` path, but its description still
  requests `DISCARD`. The patch now hooks `0x254FAF` / `0x2724E0` and forces `FLIP_DISCARD`;
  the legacy `0x2551DD` path remains as a fallback. `AllowTearing` is applied both when creating
  the swap chain and at Present, and testing reports `current FLIP_DISCARD 1` and
  `current tearing 1`.

- **x64 startup prompts now appear before the game window, and unknown games no longer block startup** (`5be9733`)

  Showing dialogs directly from `DllMain` could deadlock under the loader lock, while a delayed
  worker let the game create its window first. The patch now intercepts the game's dynamic
  `GetProcAddress` lookup of `CreateWindowExA/W` and shows queued messages immediately before the
  first window is created. Unknown games warn and continue without the patch; a hash mismatch
  with a matching filename shows a warning and continues.

### Added

- **x64 now supports th06nc v1.07b with the same runtime features as v1.07a** (`f691356`)

  Added the `th06nc v1.07b` SHA-256, filename fallback and a version-specific address table, with
  Update, Render, Present, replay speed control, object interpolation, ImGui, diagnostics and
  crash reporting connected. The v1.07b input task saves the physical action mask, so replay
  slowdown still follows the game's low-speed movement key. When thprac owns the Update call,
  the patch mirrors the Focus action into the Shift byte thprac reads, leaving slowdown and the
  `/N` readout to thprac.

- **The x64 loader now has localized prompts, Unicode multi-game selection and th06nc v1.07a filename fallback** (`5be9733`)

  Console prompts and the no-game message box support Simplified Chinese, Japanese and English,
  and game lists are written as Unicode. When several games are present, the loader lists them
  by number and waits for a choice. A hash mismatch can fall back to `th06nc.exe`,
  `th06nc v1.07a.exe` or `th06nc_v1.07a.exe`; `th06nc v1.07b.exe` is not mistaken for 1.07a.

- **Added a behavior-based fallback for x64 thprac UI state discovery** (`5be9733`)

  A known thprac hash still uses the fast path. When the hash is unknown, `ToolStateX64` collects
  32-bit values equal to 2 in thprac's writable sections, filters them to 0 after the normal
  `ScreenFlip`, and enables UI replay only when one candidate remains after three frames. The
  fallback does not depend on a thprac version or fixed RVA and should cover later builds that
  keep the `GameGuiProgress` state machine.

- **x64 enemy-bullet interpolation now covers spawning and despawning states 2-5** (`5be9733`)

  The reverse-engineered th06nc bullet update at `0x10870` scales velocity by `1/2`, `1/2.5`,
  `1/3` and `1/2` for states 2, 3, 4 and 5. State 0 remains inactive and is skipped. Spawning
  and despawning bullets now participate in interpolation instead of only state 1.

### Changed

- **th06nc v1.07a now has the same transition extra-frame gate and swap-chain fallback method as v1.07b** (`e9b3a2b`)

  v1.07a now sets `render_chain_transitioned` when a render task returns 3, 4 or 5, skipping
  extra interpolation presentations for that frame; normal returns still take the original
  `0x3C056` path. Its Factory and D3D11 device addresses are also defined, so the legacy
  swap-chain fallback tries Factory2 before falling back, matching v1.07b. Diagnostics now
  include the `transition gate` state.

- **Removed x64 ImGui text for unimplemented options and renamed the game label to th06nc v1.07a** (`5be9733`)

  Removed labels for `BetterRenderPipeline`, `FixBulletPixelSnapping`, `D3D9Ex`,
  `FullscreenRefreshRate`, `ForceRatio_4_3`, `DebugWait`, `CalcFPS`, `AlwaysBlt`,
  `GameOverride`, `[Window]` and other x86-only options that do not exist in x64. The game enum and
  diagnostic version now use `th06nc v1.07a`.

## 2026-12-05

### Added

- **The x64 runtime now has its own ImGui settings, configuration and replay controls** (`1285864`)

  The x64 DLL now carries its own ImGui overlay, text loading, editor input, diagnostics and
  replay controls instead of borrowing x86 sources. Configuration uses `[Imgui]`, `[Rendering]`
  and `[Option]`; Flip Discard/tearing sit above interpolation; the game FPS, replay
  fast-forward and slowdown rows have an explicit Apply action; interpolation defaults to the
  display refresh rate. Replay fast-forward shows `xN` and slowdown shows `/N`, matching
  thprac's th06nc behaviour.

- **Retained the x64 interpolation boundary fixes** (`1285864`)

  A logic rate above the presentation target is no longer truncated at the display refresh rate;
  interpolation pauses when the target catches up with logic; the carry is cleared when either
  rate changes; and the per-frame extra-presentation cap remains. Returning from a high logic
  rate to normal no longer leaves interpolation disabled for a long time.

### Fixed

- **x64 now shuts down D3D11 cleanly and exports oilp_crash.txt** (`3953bc8`)

  Shutdown releases the ImGui D3D11 backend, overlay resources and cached state while
  `d3d11.dll` and `dxgi.dll` are still loaded, and the Present hook stops calling the graphics
  API once shutdown begins or either module is unavailable. A vectored exception handler records
  the first fatal exception with its code and address, access-violation details, x64 registers,
  memory regions, nearby code bytes and the loaded module list.

## 2026-11-12

### Added

- **The x64 runtime for Touhou 6 NC now supports object-level frame interpolation** (`37a6ad9`)

  The x64 runtime for `th06nc.exe` now preserves the original Update Chain rate and only repeats
  the game's Render Chain, final composition, and Present. Extra frames reuse the game's native
  D3D11 rendering path and existing Present/overlay hook, while object and rendering state is
  restored around each pass. No Update Chain runs during extra Render or Compose.

  The current coverage includes ordinary enemy bullets in state 1, the player and both options,
  player shots, and straight lasers. Enemy bullets use their current velocity and state scale;
  the player uses the current input and character speed table; options, player shots, and lasers
  use measured motion between logic frames. Reuse guards check object type, logical position, and
  draw position. Laser angles use the shortest arc.

  Enemy bullets and lasers do not advance in extra frames while time is stopped, the game is
  paused, or object updates are blocked. The game's native FPS accounting is saved and restored
  around the extra final composition, so its FPS text continues to report the real logic/main-loop
  rate. Test logs show about 60fps of main-loop updates and zero Update calls during extra Render
  or Compose.

  `[Interpolation]` accepts the x86 formats `0`, `1`, `-1`, `N`, and `*R`, with separate
  `EnemyBullets`, `Lasers`, `PlayerBody`, and `PlayerShots` switches. The D3D11 swap chain can
  optionally use `ALLOW_TEARING`, so submissions above the display refresh rate can affect latency
  or tearing. Official thprac UI replay state is discovered through a `thprac64.dll` version table;
  UI replay is disabled for an unrecognised version.

  Enemy bodies and curved lasers are not covered yet. The exact pre-spawn empty-slot hook for
  player shots is still unidentified, so same-frame slot reuse is currently handled through object
  state, shot type, logical-position, and draw-position guards.

## 2026-11-11

### Added

- **Synchronized GameFPS, replay speed and multiplier display with official thprac** (`e77dfcd`)

  thprac takes over th06nc's update call and replay speed controls. When `thprac64.dll` is present,
  GameFPS now follows thprac's limiter setting, while replay fast-forward and the native `xN`
  display are left to thprac; the previous hard-coded `x8` display is gone. The patch still reads
  the game's remapped low-speed action, uses it to invoke thprac's white `/N` slowdown indicator,
  and counts updates that actually execute at the update-chain entry so the BGM can be realigned
  when slowdown ends.

  Verified with official thprac: non-default fast-forward values display correctly, remapped
  slowdown and BGM realignment work, both overlays coexist, and the game remains at 60 FPS.
  Without thprac, the existing `ReplaySlowRate`, `ReplayFastRate` and `GameFPS` paths are unchanged.

## 2026-11-10

### Fixed

- **The overlay no longer disappears when the window loses focus** (`284d165`)

  The game continues rendering and presenting while its window is in the background, but the
  overlay previously turned itself off when the foreground-window check failed. The overlay now
  continues to refresh and draw, including the Present FPS and frame-processing time readouts.
  `ShowOverlay = 0` still turns it off normally.

## 2026-11-09

### Added

- **Added a standalone x64 DLL, loader and configuration system** (`3f2f217`)

  Added `openinputlagpatch_x64.dll`, `oilp_loader_x64.exe`, SHA-256 version detection and the
  global configuration file
  `%APPDATA%\ShanghaiAlice\oilp_custom\openinputlagpatch_x64.ini`. The loader can inject after
  starting a game or attach to an already running supported process.

- **Retained GameFPS, replay slowdown, overlay, console and flip-model support in the x64 runtime** (`3f2f217`)

  `GameFPS` takes over the game's main-loop frame limiting. Holding Left Shift during replay slows
  playback by `ReplaySlowRate`, shows the corresponding multiplier in the native replay indicator,
  and realigns the BGM when the key is released. `ShowOverlay` draws the actual Present FPS and
  frame-processing time directly onto the game backbuffer without creating another window that
  could downgrade flip presentation. `DebugConsole` opens a debug console, and
  `ForceFlipDiscard` requests `DXGI_SWAP_EFFECT_FLIP_DISCARD` before swap-chain creation.

- **Retained U-key diagnostic export** (`3f2f217`)

  `oilp_diag.txt` records the x64 version, configuration, hook state, swap-chain model, replay
  slowdown state, BGM realignment, player position and the last 300 game frames.

- **Replay slowdown now reads the game's own low-speed movement action** (`2a41c58`)

  The patch no longer polls physical Left Shift. It saves the frame's live synthesized input before
  the game writes replay input into the logical state, then triggers slowdown from the low-speed
  movement action bit. In-game remapping, alternate bindings and third-party key changes continue
  to work.

- **Added the configurable replay fast-forward multiplier `ReplayFastRate`** (`2a41c58`)

  The default is `8`, matching the original game, and the accepted range is `1` through `128`.
  Holding the game's configured shoot key runs the native replay acceleration loop at this
  multiplier, and the native replay indicator shows the matching `xN` value.

### Changed

- **Temporarily retained the overlay's former interpolation-rate row** (`3f2f217`)

  The current x64 build has no interpolation, so this row reports actual Present FPS instead of an
  interpolation target.

### Fixed

- **Fixed frequent startup crashes when `ReplayFastRate` was not 8** (`2a41c58`)

  Older WER records confirm the same crash existed before the multiplier feature; it occurred while
  the overlay released D3D11 COM objects. Overlay resource lifetime is now serialized with an
  exclusive lock, pointers are cleared before release, and D3D objects are no longer released under
  the loader lock from `DllMain(PROCESS_DETACH)`. Repeated non-8 startup tests complete normally.

### Removed

- **Removed the th06nc x64 interpolation and Render Replay implementation** (`3f2f217`)

  Object extrapolation, extra frames, extra presentations, render-chain replay, capture-target
  history, D3D11 resource tracing and x64 interpolation configuration were removed. The x64 ini no
  longer reads `[Interpolation]`. Interpolation entry points that remain in the shared limiter are
  used only by the existing x86 build, so x86 interpolation is unaffected.
