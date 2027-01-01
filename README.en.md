[简体中文](README.md) | English | [日本語](README.ja.md)

# OpenInputLagPatch

A **heavily work-in-progress** replacement for [vpatch](https://ux.getuploader.com/swmplv75e/), which fixes frame limiter and input lag issues in Touhou games.
**Note: Many of the new features in this fork rely heavily on Vibe Coding, so the fork may contain more bad and terrible code and bugs than usual. But we really need feedback and suggestions for improvement, please upload them via GitHub Issues!**

Contact Us
[![Discord][discord-badge]][discord] Click to join zmcx's Discord server.

QQ Group Number:1128317778
# Usage
1. Download the latest version from [Releases](https://github.com/rmzmcx/OpenInputLagPatch-MotionSmoothing/releases)
2. For most games, open the `x86` folder in the archive and copy `openinputlagpatch.dll` and `oilp_loader.exe` to the game directory
3. For Embodiment of Scarlet Devil: New Classic and Classic, open the `x64` folder and copy `openinputlagpatch_x64.dll` and `oilp_loader_x64.exe` to the game directory
4. Run `oilp_loader.exe` or `oilp_loader_x64.exe` as appropriate, or use the latest thprac and tick "Use OpenInputLagPatch (if available)" on the corresponding game's launch page
5. Installing [dgVoodoo2](https://github.com/dege-diosg/dgVoodoo2) is recommended (it gives the lowest presentation latency with the flip model; not needed for Embodiment of Scarlet Devil: New Classic or Classic)

# Compatibility
Not every game is supported, but support for more games is actively being worked on.

| Game                                     | Basic functionality | Replay speed control | Interpolation |
| ---------------------------------------- | ------------------- | -------------------- | ------------- |
| Embodiment of Scarlet Devil              | ✅                  | ✅                   | ✅            |
| Embodiment of Scarlet Devil: Classic     | ✅                  | ✅                   | ✅            |
| Embodiment of Scarlet Devil: New Classic | ✅                  | ✅                   | ✅            |
| Perfect Cherry Blossom                   | ✅                  | ✅                   | ✅            |
| Imperishable Night                       | ✅                  | ✅                   | ✅            |
| Phantasmagoria of Flower View            | ✅                  | ✅                   | ✅            |
| Shoot the Bullet                         | ✅                  | ✅                   | ✅            |
| Mountain of Faith                        | ✅                  | ✅                   | ✅            |
| Uwabami Breakers                         | ❌                  | ❔                   | ❌            |
| Subterranean Animism                     | ✅                  | ✅                   | ✅            |
| Undefined Fantastic Object               | ✅                  | ✅                   | ✅            |
| Double Spoiler                           | ✅                  | ✅                   | ✅            |
| Great Fairy Wars                         | ✅                  | ✅                   | ✅            |
| Ten Desires                              | ✅                  | ✅                   | ✅            |
| Double Dealing Character                 | ✅                  | ✅                   | ✅            |
| Impossible Spell Card                    | ✅                  | ✅                   | ✅            |
| Legacy of Lunatic Kingdom                | ✅                  | ✅                   | ✅            |
| Hidden Star in Four Seasons              | ✅                  | ✅                   | ✅            |
| Violet Detector                          | ✅                  | ✅                   | ✅            |
| Wily Beast and Weakest Creature          | ✅                  | ✅                   | ✅            |
| Unconnected Marketeers                   | ✅                  | ✅                   | ✅            |
| 100th Black Market                       | ✅                  | N/A                  | ✅            |
| Unfinished Dream of All Living Ghost     | ✅                  | N/A                  | ✅            |
| Fossilized Wonders                       | ✅                  | ✅                   | ✅            |
| Danmakufu v0.12m                         | ❌                  | ❔                   | ❌            |
| Danmakufu ph3                            | ❌                  | ❔                   | ❌            |

A ✅ in the Interpolation column indicates support for Method A (full redraw). Legacy of Lunatic Kingdom (th15) also supports Method B (layer caching). Set `InterpolationMethod = 1` under `[Rendering]` and restart the game to enable it. The patch disables interpolation when it detects Ju.N.Owen.

# Configuration
OpenInputLagPatch is configured through ini files. On startup the patch loads the global config at `%APPDATA%\ShanghaiAlice\oilp_custom\openinputlagpatch.ini`; if it does not exist, the patch creates it with the default values. It then loads `openinputlagpatch.ini` from the game executable's directory, if present: any key in that file overrides the global one. Without that file only the global config is used. Here's an example config file:
```
; OpenInputLagPatch 参考配置（[Interpolation]、[Option] 与 [Window] 三节），注释为中英双语，键名与取值保持不变。
;
; OpenInputLagPatch reference config ([Interpolation], [Option] and [Window]), with bilingual
; comments. The keys and their values are unchanged.
;
; 全局配置默认在 %APPDATA%\ShanghaiAlice\oilp_custom\openinputlagpatch.ini，不存在时会自动创建；
; 游戏目录下的同名文件会覆盖其中出现的键。
;
; The global config defaults to %APPDATA%\ShanghaiAlice\oilp_custom\openinputlagpatch.ini and is
; created automatically when it does not exist; a file with the same name in the game directory
; overrides the keys it contains.

[Rendering]

; 改用按图层建立的 ANM 精灵索引，不再每帧重建或每层扫描整条链表。
;
; 天空璋（th16）的渲染链表在精灵被删除后仍会保留旧指针，绘制时可能访问已释放的内存；
; 同一帧里父精灵先于子精灵被释放时，子精灵的析构还会写进父精灵留下的链表节点。
; 打开后会在 tick 结束时重建对应图层的链表，并让子精灵先于父精灵释放。
; 鬼形兽（th17）及以后每个图层的绘制原本都会扫描 world 与 ui 两条完整链表，补帧多次呈现时
; 开销随图层数放大；打开后每层只遍历自己的索引。改完需要重启游戏。
;
; Index the ANM sprites by layer instead of rebuilding or scanning the whole lists.
;
; Hidden Star in Four Seasons (th16) keeps deleted sprites on its draw lists, and a parent can be
; freed before its children in the same tick. On, the affected layer list is rebuilt at the end of
; the tick and children are freed before their parent. From th17 on, every layer draw scans both
; the world and UI lists; this makes each layer visit only its own index. Takes effect after a
; restart.
;
; 默认 / Default: 1
BetterRenderPipeline = 1

; 红魔乡（th06）的精灵绘制在把位置交给 D3D 之前会把精灵中心四舍五入到整像素，
; 圆形弹、自机弹这些没有 SET_AUTO_ROTATE 的精灵因此只能按整像素移动：
; 补帧额外帧算出来的分数位置会在这一步被吃掉，连续几个额外帧看起来仍是同一个像素。
;
; 打开后取消这两处取整（两条 frndint 换成 NOP），0.5 像素的中心补偿照旧保留。
; 只改最终送给 D3D 的矩阵平移量：子弹位置、速度、碰撞、擦弹、随机数、计时器与录像数据都不受影响，
; 与 Interpolation 无关（纯 60Hz 下同样生效）。
; 文字、HUD、自机、敌人这些不在子弹图集里的精灵，在绘制入口仍按原样取整，保持原来的像素对齐。
; 目前实现于 th06；遇到不匹配的可执行文件会跳过并在控制台说明原因。
;
; The sprite drawing in EoSD (th06) rounds a sprite's centre to whole pixels before it hands the
; position to D3D, so the round bullets and the player's own shots - every sprite without
; SET_AUTO_ROTATE - can only move a whole pixel at a time: the fractional positions the extra
; presentations extrapolate to are thrown away there, and several of them in a row look like the
; same picture.
;
; On, that rounding is removed (two frndint instructions become NOPs) and the half-pixel shift for
; the pixel centre stays. Only the matrix translation handed to D3D changes: bullet positions,
; speeds, collision, grazing, random numbers, timers and replay data are untouched, and this works
; independently of Interpolation (the 60hz picture changes too).
; The small bullet sprites also get a texture of their own, so a sample that strays past a sprite's
; edge is clamped to that edge instead of reading the sprite next door.
; Sprites outside the bullet atlases - text, the HUD, the player, the enemies - are still rounded
; at the entry of the draw, so they keep the alignment they had. Currently implemented for th06; an executable that does
; not match is skipped with a note in
; the console.
;
; 默认 / Default: 1
FixBulletPixelSnapping = 1

; 补帧（动态平滑）：在游戏自己的帧之间多画几帧，游戏保持自己的帧率，但呈现得更频繁。
;
; 多出来的那些帧是「外推」出来的：把每个要动的物体按「位置 += 速度 × 这一帧的小数部分」前移，
; 画出来之后再立刻还原，所以游戏自己的逻辑和随机数完全不受影响。这里没有保存上一帧、也没有做
; 反向插值——是单向的向前外推（extrapolation），不是常见的双向插值。
;
; 支持补帧的作品见 README 的兼容性表。
; See the compatibility table in the README for supported games.
; ShowOverlay 勾了「帧率」这一项时，会显示实际呈现率（每秒呈现多少次）。
;
; 取值：0 关闭；1 补到显示屏刷新率（144hz 显示器就呈现 144fps，60fps 逻辑则是每帧 2/3 次交替）；-1 取显示屏刷新率里游戏帧率的最大整数倍（间隔最均匀）；
;       N 每游戏帧呈现 N 次；*R 按固定呈现率（例如 *144，小数部分会在帧与帧之间累计）。
;
; Frame interpolation (motion smoothing): draws extra frames between the game's own ones, so the
; game stays at its own frame rate but is presented more often.
;
; The extra frames are made by *extrapolating*: every object that is moved forward is put where it
; will be a fraction of a frame from now (its position plus its velocity times that fraction),
; drawn, and put back again, so the game's own logic and its random numbers never see it. No
; previous frame is kept and nothing is interpolated backwards - this is forward extrapolation.
;
; 0: off, 1: present at the display's own refresh rate (a 144hz display shows 144fps, which for
; 60fps logic is 2 and 3 presentations a frame alternating), -1: pick the largest whole multiple of
; the game's frame rate the display can show (evenly spaced presentations),
; N: present N times per game frame, *R: present at R frames per second (e.g. *144)
;
; 检测到 Ju.N.Owen（junowen.dll 或 th19_junowen.dll）时，补帧会强制关闭，游戏内无法更改补帧设置。
; Ju.N.Owen（junowen.dll または th19_junowen.dll）を検出すると、フレーム補間が無効になり、ゲーム内で補間設定を変更できなくなります。
; When Ju.N.Owen (junowen.dll or th19_junowen.dll) is detected, frame interpolation is disabled
; and its in-game settings are locked.
;
; 默认 / Default: 1
Interpolation = 1

; 上面的 Interpolation 是总开关。以下几个开关只在总开关开启时，选择要外推的内容。
; The Interpolation setting above is the master switch. The following switches select what is
; extrapolated while the master switch is on.
;
; 是否补帧自机本体（包括子机/option、orb 等跟随自机的东西）。
; Whether to extrapolate the player body (including options, orbs and other things that follow it).
;
; 是否补帧自机子弹。
; Whether to extrapolate the player's own shots.
;
; 是否补帧敌弹和直线激光。
; Whether to extrapolate enemy bullets and straight lasers.
;
; 默认 / Default: 1
    PlayerBody = 1
    PlayerShots = 1
    BulletsAndLasers = 1

[Option]

; 目标帧率。
; 超过 60 不会让画面更顺滑，只会让游戏跑得更快。
;
; Target framerate of the game.
; Going above 60 doesn't make the game any smoother, it just makes it faster.
;
; 默认 / Default: 60
GameFPS = 60

; 是否允许控制 replay 回放速度（会覆盖游戏自带的回放速度控制，如果有的话）。
;
; Allow controlling the speed of replay playback.
; This will override the in-game replay speed control if it exists.
;
; 默认 / Default: 1
ReplaySpeedControl = 1

; 回放快进时的目标帧率（回放中按住 LCTRL 或射击键）。
;
; Target framerate for replay skipping (hold LCTRL or attack key during replay playback).
;
; 默认 / Default: 480
ReplaySkipFPS = 480

; 回放慢放时的目标帧率（回放中按住 LSHIFT）。
;
; Target framerate for replay slowdown (hold LSHIFT during replay playback).
;
; 默认 / Default: 30
ReplaySlowFPS = 30

; 距屏幕刷新多少毫秒时开始跑游戏逻辑。越小越好，但太小会让游戏来不及跑完，反而增加输入延迟。
;
; Amount of time in milliseconds before screen refresh to try running the game logic.
; Lower is better, but it comes with a higher risk of the game not being able to run in time and
; causing more input lag.
;
; 默认 / Default: 2
BltPrepareTime = 2

; 帧间等待方式：0 纯自旋等待（非常准，但很吃 CPU）；1 vpatch 的做法（视机器可能有跳帧风险，但 CPU 占用低得多）。
;
; Chooses the method used for waiting between frames.
; 0: Basic spinwait (very accurate, but uses lots of CPU), 1: vpatch (slightly higher risk of
; skipping a frame depending on PC, but uses way less CPU).
;
; 默认 / Default: 1
Sleep = 1

; 用 Direct3D9Ex 取代 Direct3D9，可以再减少 0~2 帧输入延迟。
; th09.5 及以下如果没有用 d3d8to9 则无效。
; （dgVoodoo2 也不走 D3D9，但它用 flip 模型交换链呈现，对输入延迟至少同样好。）
;
; Use Direct3D9Ex instead of Direct3D9 to allow reducing input lag by 0 to 2 frames.
; Has no effect on Touhou 9.5 and below if d3d8to9 isn't being used.
; (dgVoodoo2 doesn't go through D3D9 either, but it presents with a flip model swapchain, which is
; at least as good for input lag.)
;
; 默认 / Default: 1
D3D9Ex = 1

; 游戏使用的刷新率：
; 0 最高刷新率；1 固定 60hz；2 60 的最大整数倍（60/120/180/240hz 等）。
;
; Chooses the refresh rate used by the game.
; 0: Maximum refresh rate, 1: 60hz, 2: Largest multiple of 60 (60hz, 120hz, 180hz, 240hz, etc.).
;
; 默认 / Default: 2
FullscreenRefreshRate = 2

; 仅当你确实无法通过显卡驱动、显示器设置或其他方式让独占全屏保持纵横比时，才使用这个选项。
; 它会把最终后缓冲重新合成为居中的 4:3 画面并在左右补黑边，但会大幅降低游戏画面质量。
; 如果游戏本身已经是 4:3，开启后画面可能被进一步压窄。
; 该选项只对独占全屏生效，窗口模式不处理；不会改变窗口大小、所选显示模式或游戏逻辑。
;
; Use this last resort only when the graphics driver, monitor settings or another method cannot make
; exclusive fullscreen preserve the game's aspect ratio. It recomposes the final back buffer into a
; centered 4:3 image with black side bars, but it significantly reduces image quality. If the game is
; already 4:3, enabling this can compress the picture further. It only applies to exclusive fullscreen
; and does nothing in windowed mode. It does not resize the window, change the selected display mode or
; alter game logic.
;
; 默认 / Default: 0
ForceRatio_4_3 = 0

; 画补丁自己的小 overlay，两行读数可以分别开关（它们的和就是这个值）：
;   0  都不显示（等于完全没有 overlay）
;   1  「帧率」：实际呈现率（每秒呈现多少次）。只有补帧开着时才有意义，所以补帧关闭时这一项不显示
;      （单独显示时它就贴在左下角）
;   2  「延迟」：左下角那行渲染耗时（`0.65/2.00ms` = 游戏自己这一帧花了多久 / BltPrepareTime 的设定值，调 BltPrepareTime 就看它）
;   3  两个都显示
;
; Draws the patch's own little overlay; its two readouts are switched on separately (this value is
; their sum):
;   0  neither (no overlay at all)
;   1  the rate readout: how many frames a second are actually presented. It only means something
;      while the interpolation is on, so it isn't shown with the interpolation off (on its own it
;      sits at the left edge)
;   2  the render time line: "0.65/2.00ms", how long the game's own part of the frame took and what
;      BltPrepareTime is set to (the line that setting is tuned with)
;   3  both
;
; 默认 / Default: 1
ShowOverlay = 1

; 打开控制台窗口，方便调试。
;
; Opens a console for debugging purposes.
;
; 默认 / Default: 0
DebugConsole = 0

; 启动时弹一个消息框，方便挂调试器。
;
; Opens a message box on boot to allow attaching a debugger.
;
; 默认 / Default: 0
DebugWait = 0

; 修复东方妖妖梦（th07）左下角当前樱点超过 999999 后的显示和排版异常，
; 以及 Boss 符卡 Bonus 达到 100000000 以上时精灵数字只按 8 位拆分、导致越界精灵混入的问题。
; 只调整 HUD 显示，不改变实际樱点、Bonus、得分、结算或 replay 数据；仅对 th07 生效。
;
; Fix the current Cherry layout above 999,999 and the Spell Card Bonus readout at 100,000,000
; and above in Perfect Cherry Blossom (th07). The original Bonus HUD only splits eight sprite
; digits, so a ninth digit produces an out-of-range sprite index and mixes unrelated HUD artwork.
; This only changes HUD display code; gameplay values, results and replay data are unchanged.
; th07 only.
;
; 默认 / Default: 1
FixTH07Cherry&BonusDisplay = 1

; 修复东方风神录（th10）在同一次游玩里重复保存 replay 时，第二份及以后会出错的问题。
; 每面的帧数在保存时被累加到 stage header 里，而和它相邻的数据长度不同，这个累加前没有清零：
; 第二次保存写出的帧数是真实值的 2 倍，第三次 3 倍，依次类推。游戏播放 replay 时按这个帧数
; 读取每面数据，于是越过本面的真实数据、把下一面的 header 和输入当成这一面的按键，从第一面
; 末尾开始就还原不出原来的操作。
;
; 这个修正让保存前也把帧数清零，每次保存都重新汇总一遍，因此第二份、第三份及以后写出的数值
; 和第一份相同。第一次保存本身不受影响（那时帧数还是 0）。只改保存时写入 replay 的每面帧数，
; 不动游戏逻辑、随机数、已经存好的 replay 文件；仅对 th10 生效。
;
; Fix replay saves in Mountain of Faith (th10) when the same run is saved more than once. The
; per-stage frame count is summed into the stage header when a replay is written, and unlike the
; packed length next to it, it is never cleared before the sum: the second save records twice the
; real count, the third three times, and so on. The game reads each stage up to that count when the
; replay is played back, so it runs past the real end of the stage's data and takes the next
; stage's header and inputs as this stage's keys, which stops reproducing the run from the end of
; the first stage.
;
; The fix clears the count before the sum the way the length already is, so every save computes the
; numbers the first one did - the second, third and later files all match it. The first save is
; unaffected (the count is still zero then). This only changes the per-stage frame count written
; when a replay is saved; gameplay, random numbers and existing replay files are unchanged. th10
; only.
;
; 默认 / Default: 1
FixTH10ReplayResave = 1

; 修掉红魔乡/妖妖梦里「窗口不在前台时 DirectInput 拒绝给状态，游戏却只把『设备丢失』当失败，
; 于是继续读一份从没被填过的缓冲区」造成的乱按键、按键卡住（相当于 vpatch 的 FixInputGlitching；
; vpatch 是在它的 AlwaysBlt 里一起做的）。
;
; 永夜抄与妖妖梦那种「自机读的是上一帧输入副本」的 1 帧输入延迟**不在这个选项里**：那两处是
; vpatch 无条件生效的代码，oilp 现在也一样无条件生效，与本选项无关。
;
; Fixes the keyboard state EoSD and PCB read while their window is not in the foreground: the
; device refuses to hand the state over, but the game only treats "device lost" as a failure and
; goes on reading a buffer that was never filled in - keys show up as pressed out of nowhere, and
; they can stay stuck (vpatch does this as part of its AlwaysBlt).
;
; The input-timing fix for PCB and IN - the player reading a copy of the input that the game only
; advances later - is NOT this option: vpatch applies it unconditionally, and so does oilp now.
;
; 默认 / Default: 1
FixInputGlitching = 1

; 是否接管游戏自己测量的帧率（相当于 vpatch 的 CalcFPS，默认同为 1）。
;
; th06 至 th09.5 每一帧给一个计数器 +1，每半秒用这段时间除一次，得到自己的帧率；
; 这个读数决定它把那一秒里多少算作"丢掉的帧率"（结果画面显示的处理落ち率，以及录像里记的
; 那个值，都是从这里算出来的）。只要有一个半秒窗口落在读盘 / 切换场景的卡顿上，这一局的
; 处理落ち率就会被那一次拖住（所以短关卡、过场待得久都会看到几个百分点）。
;
; 打开后本补丁不再让游戏自己算：改用限帧器实测的帧率交给它（和 vpatch 的 CalcFPS=1 同一个
; 思路），处理落ち率因此保持 0.00%、帧率文字也不再忽高忽低。关掉则完全按原版行为。
;
; Whether the patch should replace the frame rate the game measures for itself (vpatch's CalcFPS,
; which also defaults to 1).
;
; The games from th06 through th09.5 add one to a counter every frame, divide it by the
; elapsed half second, and use that reading to decide how much of the half second they lost:
; it is where the processing rate on
; the results screen and the value a replay records come from. One window landing on a load or a
; scene change is enough to drag a whole run's reading with it, which is why short stages and time
; spent between stages show up as a few percent.
;
; On, the patch measures the frame rate itself and hands the game that instead (the same idea as
; vpatch's CalcFPS=1), so the processing rate stays 0.00% and the frame rate text stops wandering.
; Off leaves the game to measure for itself.
;
; 默认 / Default: 1
CalcFPS = 1

; 游戏窗口失去焦点时继续渲染并呈现，切出去画面不会冻住（相当于 vpatch 的 AlwaysBlt）。
; 只对 th06 与 th07 实现。
;
; Keeps rendering while the game window isn't active, so the picture doesn't freeze after switching
; away from it (same idea as vpatch's AlwaysBlt). Only implemented for th06 and th07.
;
; 红魔乡/妖妖梦里失焦时整个 Render 会直接返回，所以只有这一项打开、FixInputGlitching 关掉，
; 才会真的跑进上面那个「读未初始化缓冲区」的坑里。
;
; In EoSD and PCB the whole render bails out while unfocused, so it takes this option with
; FixInputGlitching off to actually run into the uninitialised-buffer bug described above.
;
; 默认 / Default: 1
AlwaysBlt = 1

; 覆盖游戏检测结果，强制按指定作品处理。
; 取值见 games.h。
; 改这个大概率会直接弄坏一切，只有在 100% 确定该作品偏移完全一样时才用！
;
; Overrides game detection to a specific game.
; See games.h for possible values.
; CHANGING THIS WILL PROBABLY BREAK EVERYTHING. Only use this if you are 100% sure that the game's
; offsets are exactly the same!
;
; 默认 / Default: -1
GameOverride = -1

[Window]

; 启动时询问这次是否用全屏运行，这样不必去改游戏自己的全屏设置。
; 答「否」用窗口模式，答「是」用全屏。
; 只有东方 6~9.5 会被询问，之后的几作自带这个选项。
;
; Asks whether the game should run in fullscreen mode on boot, so the game's own fullscreen
; setting doesn't have to be changed. Answering no makes the game run in window mode, answering yes
; makes it run in fullscreen. Only Touhou 6 to 9.5 are asked, because the later games have their
; own option for this.
;
; 默认 / Default: 0
AskWindowMode = 0

; 是否套用下面这些窗口设置。它们只在游戏处于窗口模式时生效。
;
; Whether the settings below are applied to the game's window.
; They only take effect while the game runs in window mode.
;
; 默认 / Default: 0
enabled = 0

; 窗口左上角坐标（像素）。2147483648（0x80000000）表示让 Windows 自己决定位置。
;
; Position of the top left corner of the window, in pixels.
; 2147483648 (0x80000000) lets Windows pick the position.
;
; 默认 / Default: 2147483648
X = 2147483648
Y = 2147483648

; 窗口大小（像素）。0 表示保持游戏原本的大小。
;
; Size of the window, in pixels. 0 keeps the size the game would normally use.
;
; 默认 / Default: 640
Width = 640

; 默认 / Default: 480
Height = 480

; 窗口是否保留标题栏。
;
; Whether the window keeps its title bar.
;
; 默认 / Default: 1
TitleBar = 1

; 窗口是否始终保持在其他窗口之上（开启时会盖住任务栏）。
;
; Whether the window is always on top of other windows.
; This can cover the taskbar while enabled.
;
; 默认 / Default: 0
AlwaysOnTop = 0

; 是否在游戏窗口处于前台时让任务栏「让开」，而不像 AlwaysOnTop 那样一直压在其它窗口之上。
; 0 关闭；1 告诉 shell 这个窗口是全屏窗口，让任务栏退开（窗口本身仍是普通窗口）；2 只在处于前台时把窗口放进置顶层。
; 两种做法在窗口不是前台时都不会有任何效果（非置顶窗口本来就位于任务栏之下）；切到别的窗口后，游戏会正常让位。
;
; Whether the taskbar is kept out of the way while the game's window is the active window, without
; holding the window above every other one the way AlwaysOnTop does.
; 0: off, 1: tell the shell the window is fullscreen so it steps the taskbar aside,
; 2: hold the window on top only while it is the active window.
; The window is a normal one either way: switch to something else and it covers the game again.
;
; 默认 / Default: 0
CoverTaskbar = 0

```

## GameOverride

`GameOverride` is an `[Option]` entry. Its default is `-1`, which detects the game from the
executable hash. Overriding skips that hash check and applies the selected game's address table.
Use it only when the executable version, image base and function layout exactly match a supported
build; a wrong value can patch the wrong addresses and crash the game.

| Game | GameOverride value |
|---|---:|
| Automatic detection (recommended) | `-1` |
| `custom.exe`; patch installation returns immediately, so no patches are applied | `0` |
| TH06 v1.02h | `1` |
| TH07 v1.00b | `3` |
| TH08 v1.00d | `4` |
| TH09 v1.50a | `5` |
| TH09.5 v1.02a | `14` |
| TH10 v1.00a | `2` |
| TH11 v1.00a | `6` |
| TH12 v1.00b | `7` |
| TH12.5 v1.00a | `15` |
| TH12.8 v1.00a | `16` |
| TH13 v1.00c | `8` |
| TH14 v1.00b | `9` |
| TH14.3 v1.00a | `17` |
| TH15 v1.00b | `10` |
| TH16 v1.00a | `11` |
| TH16.5 v1.00a | `18` |
| TH17 v1.00b | `12` |
| TH18 v1.00a | `13` |
| TH18.5 v1.00a | `19` |
| TH19 v1.10c | `20` |
| TH19 v1.00a | `22` |
| TH20 v1.00c | `21` |

For example, force the patch onto a modified Shoot the Bullet executable:

```ini
[Option]
GameOverride = 14
```

# Technical details
*(Touhou 6-7 only)* The game loop is modified to run the drawing logic *after* the game update logic instead of the other way around, which should shave off a frame of input lag.

`Direct3DCreate9` is hooked to use `Direct3DCreate9Ex` instead, which allows the use of `IDirect3DDevice9Ex::SetMaximumFrameLatency`, which should shave off an additional 0 to 2 frames of input lag. **This only does anything for the old blt model presentation** (native D3D9, or D3D8 through d3d8to9): with dgVoodoo2 the game is presented through a DXGI flip model swapchain, whose queue is already as short as it gets, so there is nothing left for this to save - that flip model is also why dgVoodoo2 measures best for input lag.

Frame interpolation (`Interpolation`) presents every game frame more than once: the game keeps running at its own frame rate, and the patch draws the same state again right after the game's own present, spreading the extra presentations over the rest of the frame (a 60fps game on a 180hz display gets one at 0, half a frame and one frame). ZUN's engine separates the logic from the rendering, so drawing the same state again is safe by itself; for the extra presentations to show motion, the patch moves what is on screen forward by "velocity × the fraction of a frame" before each of them - the same movement the game applies itself - and puts it back right after the render, so the game's own logic never sees the moved positions. The extras go through the device's own Present rather than the hooks tools put in front of it (which measure the input latency assuming one present per game frame, and would report a fraction of a frame with the extras), and the overlay a tool has already built is drawn into every one of them without running any of its UI or input code (holding a direction key won't skip through its menus). See the [compatibility table](#compatibility) for supported games and versions. The objects that move between frames vary by game. Method A typically moves bullets, the player (with its options and its shots - in th17 that includes what the hyper draws, and in th18 what the player's ability cards draw around it; th19 is a versus game with one set of managers per side, so every one of the above is done for both sides there, and its own shots do not live on the bullet manager's chains at all, so they - like its lasers - are extrapolated from a step measured every frame; th20 runs on th19's engine but is a single player game, and its own shots live in a pool of 256 slots the player owns whose drawn position is baked into a sprite while they update, so both the slot and the sprite are moved; Touhou 8 is the earlier engine, where the player, its shots and the familiars only have their drawn position written into a sprite while that sprite is drawn, so the player is nudged at the call that draws it and the shots and familiars have their own positions moved instead; the familiars are four slots whose draw callback is set at runtime and shared by every team; and its shots, familiars and lasers have no velocity to read, so their steps are measured every frame too; Touhou 6 runs on that same engine with three things of its own: its own shots are drawn from the sprite's own position rather than the logical one (only the sprite's is moved, the logical position is not touched at all), its player carries two orbs (this game's familiars, shown from power 8 on and placed by a focus state machine, and the shots with a spawnPositionIdx fire out of them), and an extra presentation has to put the depth buffer back the way the frame's own pass found it - the calculation chain clears it once a frame, and without clearing it the things this pass draws first are hidden behind the depth the pass before it left, which showed as the background and the circles around an enemy flashing - along with both copies of the camera (the game's own, which the stage is culled and projected with, and the device's); its AnmManager also checks the texture cache inside the "the sprite changed" branch, so the whole set of current* caches is forgotten before an extra draws), and straight lasers, and the menus' and the pause screen's text is not drawn twice by the extra presentations either (Touhou 8's string list is drawn and cleared inside the same pass, so it never could be). The enemies are not interpolated - their animation scripts place them and there is no velocity to read - and the curve lasers are left alone, as the requirements say.

Shoot the Bullet (th09.5) moves only enemy bullets, straight lasers, the player and the four child/viewfinder components that follow it. The game has no player-shot object group, so `PlayerShots` moves nothing here; BOSS and enemy bodies, the shutter, photo strip, HUD and score text stay in the game's own frame. The screenshot request and the `snapshot/th###.bmp` write complete in the game frame's Present tail before any extra presentation, so a saved photo cannot contain a projected frame.

Finally, the in-game frame limiter is disabled and a heavily simplified version of vpatch's frame limiter is used.

# Known issues

- At high interpolation targets the presentation rate can drop after playing for a while; see [KNOWN_ISSUES.md](KNOWN_ISSUES.md).

# TODO
- Support more games
- fix bugs and add more features
- extend the frame interpolation to more games; the enemies and the curve lasers are out of scope for now, as the requirements say
- Take a look at vpatch's `AutoBltPrepareTime` algorithm(Not sure)
- Probably more stuff I forgot

[discord]: https://discord.gg/baE2vffeMj
[discord-badge]: https://img.shields.io/discord/1174662479385735188?color=%237289DA&logo=discord&logoColor=%23FFFFFF
