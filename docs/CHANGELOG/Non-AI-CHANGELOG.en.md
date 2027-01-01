# Changelog

[简体中文](Non-AI-CHANGELOG.zh-CN.md) | English | [日本語](Non-AI-CHANGELOG.ja.md)

## v2.0
### Happy New Year, everyone!
### Changes for both x86 and x64
- The Info tab in the in-game ImGui settings now shows the patch version.
- The patch now checks GitHub for the latest official release in the background when you start a game.
  - If an update is available, a notification appears for five seconds after the startup notice ends.
  - The Info tab in ImGui also shows when a new version is available.
  - Automatic checks are on by default. You can turn them on or off in the INI file or the Config tab in ImGui.
  - The patch checks once every 24 hours. All games share the result, and a failed check won't interrupt gameplay. The latest version is cached in the global `oilp_custom` configuration folder.
  - There are no plans for one-click downloads at the moment.
- Improved how interpolation prioritizes a stable game logic frame rate to reduce gameplay speed issues. There may still be bugs.
- Reworked the interpolation system to make it more consistent and stable across games.
- Improved interpolation diagnostics.
- Fixed a bug that could read the refresh rate of the wrong monitor on multi-monitor setups.
- The fullscreen refresh rate setting now tells you to restart the game after changing it.
- Fixed issues with arrow keys, numpad keys, punctuation keys and some keyboard shortcuts.
- Fixed a bug that could cause the loader to confuse 32-bit and 64-bit games with the same executable name.
- Fixed a bug that could disable the frame limiter if the `Sleep` setting was invalid.
- Fixed another issue with the player's position during time stops in Embodiment of Scarlet Devil and its Classic and New Classic editions.
### Changes for x86
- Added frame interpolation for the following games
  - Great Fairy Wars (th12.8)
  - Violet Detector (th16.5)
- Added Method B for frame interpolation. It reduces the cost of drawing extra frames by redrawing backgrounds and UI elements less often, which can improve performance on some lower-end systems.
  - Currently only available in Legacy of Lunatic Kingdom (th15).
  - Method B may conflict with patches such as `dgVoodoo2`. We've made targeted fixes, but rendering issues may still occur. If you run into problems and have enough performance to spare, consider sticking with Method A.
  - Method A is still the default. To switch to Method B, use the in-game settings or set `InterpolationMethod = 1` under `[Rendering]` in the INI file.
  - Restart the game for the change to take effect.
  - Thanks to [365daysdreamer (Phiomoe)](https://github.com/365daysdreamer) for the original implementation of Method B.
- Phantasmagoria of Flower View (th09)
  - Fixed flickering of the `少女祈祷中 Now loading` logo at startup with interpolation enabled.
  - Fixed potential interpolation issues when the action pauses or the scene changes.
- Undefined Fantastic Object (th12)
  - Improved the previous score display fix so scores above 4.295 billion now display correctly. (This is pretty much useless, honestly. I just noticed the display still broke above 4.295 billion while watching a TAS scoring video and figured I'd fix it since I had time to kill...)
- Double Spoiler (th12.5)
  - Fixed a bug that could prevent parts of the scene from being restored correctly when interpolation was interrupted or the scene changed.
- Wily Beast and Weakest Creature (th17)
  - Fixed interpolation being applied to animal spirits by mistake.
- Unfinished Dream of All Living Ghost (th19)
  - Improved Ju.N.Owen detection. When detected, the patch disables interpolation and locks the related settings.
- Fossilized Wonders (th20)
  - Fixed another issue that weakened or disabled screen shake with interpolation enabled.
- Improved interpolation stability during stage and scene transitions in th16–th20.
- Fixed a bug that could cause ImGui settings to be lost when reading older configuration files.
- Fixed a bug that could select the wrong fullscreen refresh rate after a resolution change.
- Fixed a bug that could cause the game to exit with an error if you manually entered an invalid fullscreen refresh rate.
### Changes for x64
- Added support for the following game versions
  - Embodiment of Scarlet Devil: Classic (th06c) `v1.03b`
  - Embodiment of Scarlet Devil: New Classic (th06nc) `v1.09`
  - Previously supported versions still work.
- Embodiment of Scarlet Devil: Classic
  - Fixed player interpolation so it uses the existing input prediction algorithm.
  - Fixed the target frame rate calculation when interpolation follows the monitor's refresh rate.
  - Fixed visual glitches in some backgrounds and during scene changes.
  - Removed substantial unnecessary overhead when interpolation is off.
- Embodiment of Scarlet Devil: New Classic
  - Fixed large errors in the player's interpolated position in v1.08.
  - Fixed a bug that could make the player appear to move outside the playfield near its edges with player interpolation enabled.
  - Fixed incorrect movement limits for the player in older replays.
  - Fixed a bug that could leave the game without a frame limit if some patch features failed to initialize.
- Fixed enemy bullets and other objects jumping back and forth during slow-motion replay playback.
- Fixed custom speed settings still affecting replays with replay speed control off. Turning it off restores the game's original 8× fast-forward speed.
- Fixed the replay fast-forward multiplier sometimes failing to update after switching configurations.
- Fixed local configurations failing to inherit global keyboard shortcuts.

## v1.16
### x86 version
- ImGui UI/configuration changes:
  - The global configuration file can now be reset with one click from the settings UI, making it easy to restore the defaults or update to new contents
  - Unnecessary characters are no longer loaded, preventing rendering problems and unnecessary performance overhead from loading too much unused data
  - The `Information` tab in ImGui now shows the game, version number, and whether it is the original version
  - Added the ini setting `[Imgui] ShowInterpolationDiagnostics`, corresponding to `Interpolation diagnostics` in the ImGui UI; the interpolation results can be viewed in real time in the `Information` tab
- Frame interpolation changes:
  - Interpolation can now be toggled on and off normally in game regardless of whether it was enabled at startup, without restarting the game
  - Fixed Replay player interpolation not taking effect; the player is now interpolated by reading the Replay input
  - th08 no longer tries to extrapolate during the spell-card deathbomb time stop or Sakuya's time stop, preventing visual jitter
  - Adjusted and improved player option interpolation for th17-th20
  - Optimized the interpolation checks in th19 and th20 (fewer per-object address checks on the hot path)
  - Fixed a crash that occurred after the game had been running for a short while with th20 interpolation enabled
  - Fixed interpolation remaining disabled for a long time after raising and then restoring the game logic frame rate
  - Fixed the patch's built-in ImGui being incorrectly interpolated when forced 4:3 and interpolation were both enabled
- `FixBulletPixelSnapping` (bullet pixel alignment) changes:
  - Fixed it affecting some non-bullet content
  - Changed the th06 algorithm so bullets (especially ring bullets) no longer become abnormally dark
- The x86 version no longer mistakes `th06nc` for original th06
### x64 version
- This version adds full support for the first time. Most of the x86 patch base framework (DLL, oilp_loader, ini configuration, ImGui, etc.) is supported
- Currently supported games:
  - th06nc v1.07a
  - th06nc v1.07b
  - th06nc v1.08
  - th06c
- Features available in all currently supported games:
  - Forces the `Flip Discard` presentation model, reducing input latency in borderless fullscreen mode
  - `Allow Tearing` can be enabled when the `Flip Discard` presentation model is used, supporting an interpolation target above the display refresh rate
  - Full frame interpolation, matching the x86 version
  - Game logic frame rate modification
  - Replay speed control (including slowdown playback, native BGM seeking during slowdown, and adjustable fast-forward and slowdown multipliers)
  - Partial support for [TWC thprac](https://github.com/touhouworldcup/thprac) (currently only th06nc v1.07a and v1.07b), synchronizing GameFPS, Replay speed settings, and ImGui rendering during interpolation
  - Changing the display refresh rate in exclusive fullscreen mode; defaults to following the display refresh rate
## v1.15
- Added frame interpolation support for Phantasmagoria of Flower View
  - The screen-shake issue with interpolation in Phantasmagoria of Flower View has also been handled, but it has not been tested and may have bugs
  - The next interpolation update plan: the next update will add support for th12.8 and th16.5. The `v1.00a` version of Unfinished Dream of All Living Ghost will not receive interpolation support, and many of the new features mentioned below will not be added to that version either; support is not planned for now
- Fixed the missing screen-shake handling for interpolation in Shoot the Bullet and Unfinished Dream of All Living Ghost
  - Unfinished Dream of All Living Ghost has not been tested in much detail
- Added an ImGui-based startup prompt and in-game settings, opened in game with `Ctrl+shift+O` by default; the settings UI supports Simplified Chinese, English, and Japanese (note: the English and Japanese descriptions are currently mostly AI translations and may be inaccurate)
  - Game-specific configuration files can be created, edited, and deleted directly in the ImGui UI
  - Part of the code for `ShowOverlay`, `BltPrepareTime`, and `FixPracModeReplayCrash` was changed to better support adjustments from the ImGui settings
- Diagnostic log export improvements
  - The default diagnostic log key changed from `U` to `I`, and it can now be changed from the ImGui UI or the ini configuration
  - The diagnostic log hotkey now only triggers while the game is focused
  - The separate `oilp_display_diag.txt` is now merged into `oilp_diag.txt`
  - Fixed the player projection counters always reading 0 in the diagnostics for th10, th11, and th12
  - Added diagnostic log support to every game
  - Fixed a possible crash when exporting diagnostics in Unfinished Dream of All Living Ghost in earlier versions
- Added the `Bullet pixel alignment` option (the `FixBulletPixelSnapping` ini key), enabled by default. It draws bullets at their subpixel positions so they look smoother. Small bullets, ring bullets, note bullets, and similar are noticeably affected. All games are supported; Fossilized Wonders already implements this itself, so it was not changed.
- Added the `Better render pipeline` option (the `BetterRenderPipeline` ini key), enabled by default. It improves the underlying rendering of th16, th17, th18, th19, and th20; the specific effects are as follows:
  - Fixed the crash in Hidden Star in Four Seasons when too many bullets are cleared during the spring season release
  - Significantly improved performance in th17, th18, and th20; drops during bullet clearing are significantly reduced
  - Unfinished Dream of All Living Ghost is supported only in `v1.10c`; it should also improve performance in theory, but it has not been tested thoroughly and may have bugs
- Added the `Fix replay save errors when repeatedly saving in Mountain of Faith` option
  (the `FixTH10ReplayResave` ini key), enabled by default. In Mountain of Faith, when saving a replay multiple times from the same run, from the second save onward the frame counter in the lower-right corner is displayed incorrectly and playback starts to desynchronize as the run progresses. This feature fixes the problem at its source
  - If you already have a replay broken by this problem and want to fix it, take a look at Rueee's [RepViewer](https://github.com/RUEEE/RepViewer); the latest version of that project adds a feature to repair replays broken in this way
- The game can now interpolate normally even when the logic frame rate is higher than the display refresh rate; interpolation is limited only during replay fast-forward
- Fixed an issue where changing the game logic frame rate in Embodiment of Scarlet Devil sometimes had no effect (specifically, the frame rate in the lower-right corner stayed high, but the game still ran at 60 fps and some game logic behaved abnormally)
- Fixed an issue in Embodiment of Scarlet Devil where, during time stop, player interpolation still tried to extrapolate and render the player sprite according to the direction keys
- Fixed an issue in Embodiment of Scarlet Devil where, with interpolation enabled, the main menu fade-to-black animation played too fast
- Added `CalcFPS` support for Phantasmagoria of Flower View and Shoot the Bullet
- Fixed an issue where Mountain of Faith's replay fast-forward in the patch stacked with the game's native acceleration
- Fixed an issue where the game logic frame rate in 100th Black Market could not be changed by thprac while the patch was in use
- Fixed an issue where the logic frame rate in Unfinished Dream of All Living Ghost could not be changed by thprac when interpolation was disabled
- The patch's replay fast-forward and slow-down controls no longer take effect while a replay is paused
- The patch now forces vsync off only in games whose `custom.exe` does not have `Input Method: Fast`
- When starting in exclusive fullscreen, if the patch cannot start normally because no suitable resolution is available or for another reason, it no longer reports an error immediately; it shows a prompt and tries to fall back to windowed mode
- The patch's startup dialogs now support Japanese
- Changed the window-changing logic for the patch's `[Window]` features to improve compatibility
- Nicalis is one of the worst and most useless game companies in the world!
## v1.14
- Added frame interpolation support for Double Spoiler (the extremely fast bullets in Spell Card EX-4 are not interpolated to prevent visually seamless bullets)
- Improved the player interpolation algorithm to eliminate the half-frame visual delay in player interpolation (when paused on some screens, the player may appear to jitter in response to the direction keys, but this has no practical effect)
- Added a feature for th19 and th20 that forces the `input method` in `custom.exe` to `Fast` when the game starts (this feature had already been added for other games in the upstream repository)
- Added a renderer API for [RUEEE's thprac](https://github.com/RUEEE/thprac) to fix incorrect GUI flickering in thprac during frame interpolation in the decimal games (compatible with `thprac-CA` and later versions)
- The fullscreen-selection prompt enabled by `AskWindowMode` in th06-th09.5 and the windowed-fullscreen option built into th10 can now be closed with X
- The game executable selection window in `oilp_loader.exe` now correctly displays executables with Chinese and Japanese names, and the game-selection prompt supports multiple languages according to the system language
- When a game crashes unexpectedly, the OILP patch now automatically creates `oilp_crash.txt` in the game's root directory to help track down bugs
- Fixed the issue where Mountain of Faith and Fossilized Wonders still used the games' own replay fast-forward mechanisms when `ReplaySpeedControl` was enabled
- Fixed the issue where replay fast-forward and slowdown did not work correctly in Undefined Fantastic Object when `ReplaySpeedControl` was enabled
- When `ReplaySpeedControl` is enabled, replay fast-forward and slowdown speeds in Fossilized Wonders can now be changed through RUEEE's thprac, and `GameFPS` is compatible with thprac's game-logic frame-rate changes (compatible with `thprac-CA` and later versions)
- Fixed cases where replay continued to play at accelerated speed after the fast-forward key was released when `ReplaySkipFPS` was set relatively high
- Fixed the bug where replay fast-forward and slowdown became extremely fast when `ReplaySkipFPS` or `ReplaySlowFPS` was less than or equal to 0; values less than or equal to 0 now use the defaults of 480 fps and 30 fps
- `ReplaySkipFPS` now defaults to 480
- Fixed the issue where th10-th15 were more likely to crash during transitions and similar situations (the actual effect is still uncertain for now)
- Fixed the issue where returning to the game after switching away while using a dgVoodoo2 exclusive-fullscreen configuration stretched a 4:3 image across the entire screen (when dgVoodoo2 is detected, the `D3D9Ex` option is forcibly disabled; because dgVoodoo2 already provides a low-latency `flip model`, this has no negative effect on latency)
- Fixed incorrect rendering of player shots near the top of the playfield when frame interpolation was enabled in Embodiment of Scarlet Devil, Perfect Cherry Blossom, and Imperishable Night
- Fixed the issue where the player was forced into the upper-left corner when frame interpolation was enabled in Embodiment of Scarlet Devil and Perfect Cherry Blossom with `PlayerBody = 0`
- Fixed incorrect display of the Cherry value in the lower-left corner of Perfect Cherry Blossom and the Spell Card Bonus when those values became relatively large; this can be toggled with `FixTH07Cherry&BonusDisplay` in the ini configuration and is enabled by default
- Fixed the score display counting backwards after exceeding a certain value in Undefined Fantastic Object; this can be toggled with `FixTH12ScoreDisplay` in the ini configuration and is enabled by default
- Fixed the crash after the post-boss dialogue when playing practice-mode replays in some games (th10, th13-th17); this can be toggled with `FixPracModeReplayCrash` in the ini configuration and is enabled by default
- Added optional forced 4:3 output in exclusive fullscreen (this modification greatly reduces image quality; if a game is not displayed in 4:3, check the graphics-card and display settings first); this can be toggled with `ForceRatio_4_3` in the ini configuration and is disabled by default
- Added an option that bypasses the broken NVIDIA Detours trampoline installed over the Direct3DCreate8 entry of older dgVoodoo2 versions, fixing dx8 games failing to start on some relatively uncommon older PCs (the issue occurs in Windows 7 + Optimus + dgVoodoo2 environments); this can be toggled with `BypassNvidiaD3D8Detour` in the ini configuration and is disabled by default
- The Payday gang has obtained the Hope Diamond
## v1.13
- Fixed the bug where Wily Beast and Weakest Creature (th17) could crash when entering the next stage with interpolation enabled (affected versions: v1.11-v1.12; players using those versions should update)
## v1.12
- Added frame interpolation support for Impossible Spell Card and 100th Black Market
- Fixed interpolation jumps in some lasers in Perfect Cherry Blossom
- Fixed an option interpolation offset under certain conditions for Marisa C in Mountain of Faith
- Improved the game detection logic; non-original games no longer simply fail to start, and instead show a warning while the patch is still applied
- Various error dialogs and the fullscreen-selection dialog now support Chinese
- Added several parameters to the U-key diagnostic export for investigating interpolation failures on some PCs
- FullscreenRefreshRate now defaults to 0 (meaning the game refresh rate follows the display's maximum refresh rate in exclusive fullscreen)
- Removed the fungus acceleration refill crystal
## v1.11
- Added frame interpolation support for Shoot the Bullet (th09.5)
- Probably maybe fixed the issue where built-in screenshots in some games capture extra frames
- Interpolation can now be toggled separately (split into enemy bullets and lasers, the player body, and player shots; all enabled by default)
- Added support for a global configuration file; when the game directory has no configuration file, "%APPDATA%\ShanghaiAlice\oilp_custom\openinputlagpatch.ini" is used as the global configuration
- Fixed the black result screen in Perfect Cherry Blossom when interpolation is enabled, as well as the abnormal fade-in/fade-out speed during every stage transition in th10-th20
- Fixed the abrupt flickering horizontal laser from Starlight Typhoon in Imperishable Night when interpolation is enabled
- Fixed the background flashing when Reisen's bullets blur in Imperishable Night when interpolation is enabled
- Fixed the bug where extra frames did not correctly restore screen shake when interpolation is enabled, significantly weakening the screen shake
- Fixed the issue where a small black rectangle would still appear when the overlay should not be shown in some cases
- Added support for the Steam versions of th18-th20
- Automatically force interpolation off when th19's third-party netplay tool, Ju.N.Owen, is enabled, to prevent unexpected issues
- Removed Steven
## v1.10
- Added support for th06-th08
- Ported many of vpatch's special optimizations for the old DX8 games (some can be configured in the ini file, but keeping the default settings is recommended)
- ini configuration change: the interpolation default is now 1; when the parameter is 1, the target interpolation frame rate automatically synchronizes with the display refresh rate
- ini configuration change: the ShowOverlay = X parameter now means X=0: show neither X=1: show only the interpolation frame rate X=2: show only latency X=3: show both; the default is X=1 (latency can also be checked with thprac, and having both overlays risks blocking the enemy marker at the bottom of the playfield)
- Removed Herobrine
- Note: during development of the DX8 games, many bugs were encountered and fixed wherever possible, but they cannot be guaranteed to be stable at present. Unexpected issues may still occur, so please be aware of this.



