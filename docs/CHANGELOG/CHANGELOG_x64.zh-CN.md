# x64 更新日志

[English](CHANGELOG_x64.en.md) | 简体中文 | [日本語](CHANGELOG_x64.ja.md)

本文件记录独立 x64 分支的功能与变更，与 x86 作品的更新日志分开维护。

## 2026-12-13

### 修复

- **修复 th06nc v1.08 贴边外推和时停时的坐标恢复**（`bdcdda7`）

  原先读取的移动边界全为零，导致自机贴边后仍向外移动。现在切换当前逻辑和旧 Replay 时同步切换自机与边界，诊断日志和预测共用同一组数据。时停期间跳过外推，只有补帧实际改动过坐标才恢复，避免写回旧位置。

- **修复 th06c 实战输入预测、目标帧率和补帧超时判断**（`bdcdda7`）

  起步、松键和反向时，上一帧位移无法反映当前输入。th06c 与 th06nc 共用移动计算，实战中 th06c 重新采样输入后恢复按键历史，Replay 则读取下一逻辑帧的记录。时停时跳过自机预测。

  跟随刷新率模式直接使用显示器刷新率。补帧预算从逻辑帧开始计算，计入正常渲染耗时，等待结束后再次检查截止时间，跳过已经来不及呈现的补帧。

- **修复游戏识别、快捷键继承和 Replay 倍率同步**（`bdcdda7`）

  启动器只接受 64 位程序，避免选中同名的 32 位游戏。快捷键录入和解析统一处理方向键、小键盘、标点和组合键。局部配置未指定的快捷键继承全局值，切换配置时重新应用 Replay 倍率。无效的 `Sleep` 值改用 Vpatch 限帧。

- **修复多显示器刷新率查询并标明全屏设置生效时间**（`bdcdda7`）

  根据游戏窗口所在的显示器更新刷新率，独占全屏按对应输出选择模式。界面注明全屏刷新率重启后生效，重载配置时沿用本次启动的设置。

  本次未调整非整数倍补帧的时序。未识别的 th06nc 版本仍会显示风险提示。

## 2026-12-11

### 修复

- **th06nc v1.08 的补帧门控、旧 Replay、时停、转场和状态恢复**（`db6e114`）

  v1.08 的 `0x48E66C` 是暂停/菜单状态机，不是单独的时停字节，正常 Replay 也可能经过值 1。
  现在只有游戏模式不是 gameplay、该状态 `>=2`，或当前/旧模拟各自的真正时停字节非零时，才阻断
  对象外推。加载 v1.07 旧 Replay 时，敌弹、激光和自机切换到 v10F 的独立状态组；逻辑状态快照
  同时覆盖当前组、旧组、场景和 HUD。Render Task 返回 3/4/5 时，真实的代码洞门控会跳过该帧
  额外呈现。诊断新增 `replay version`、暂停/菜单状态和 `time-stop`。已实测确认，覆盖当前和
  旧 Replay、时停、暂停/菜单、转场、高负载场景，以及 v1.07a/v1.07b 回归和 Release 构建。

## 2026-12-10

### 新增

- **x64 支持 th06nc v1.08**（`54f2d62`）

  新增 v1.08 的 SHA-256、文件名回退、地址表和补丁入口，接通 Update、Render、Present、Replay
  加减速、对象补帧、ImGui 和诊断。x64 detour 现在保存 RAX，HUD task 的序言不再崩溃。v1.08 的
  Replay 减速不再被普通的演示/游戏状态标志误拦，原生 Replay 标识正常显示 `/N`，减速时也不再
  残留快进播放的闪烁点。thprac 的 v1.08 地址暂时保留为空，不读取 v1.07 的 Shift/远扳机全局；
  等 thprac 支持 v1.08 后再接入。已实测确认。

- **信息页显示当前作品、版本和是否为原版**（`93c3543`）

  th06nc 和 th06c 的信息页最上方现在显示例如 `TH06NC v1.07a [原版]` 或
  `TH06C [修改版]`。`[原版]` 对应精确 SHA-256 匹配，文件名回退显示为 `[修改版]`。
  中英日文案同步。已实测确认。

### 修复

- **Developer 文本编辑器打开时不再把输入映射到游戏**（`8820fb1`）

  x64 版原先只处理 DirectInput 键盘设备，但 th06nc 和 th06c 的实际输入来自各自的
  input update/task 流程。现在编辑器打开时会清空返回输入、physical input 和游戏输入状态，
  v1.07a、v1.07b 与 th06c 都覆盖，避免输入文字时触发游戏按键。已实测确认。

### 变更

- **th06nc 版本名同步为 v1.07a/v1.07b**（`37cc777`）

  官方 Replay 界面把旧版程序标作 v1.07，当前更新为 v1.08。文件名识别、界面与诊断中的版本
  字符串现在统一使用 `v1.07a`、`v1.07b`，不再使用原来的 `v1.03a`、`v1.03b`。

## 2026-12-09

### 新增

- **x64 Replay 中为自机本体和 Option 补帧**（`13cc303`）

  th06nc 和 th06c 的 Replay 现在读取录像中当前逻辑帧对应的输入记录，用该输入预测
  自机移动，不再依赖实时键盘状态。th06nc 将录像输入用于自机本体预测；th06c 在实战中
  继续使用实测位移，Replay 中则按角色速度、低速状态和版面边界计算自机步进，并把同样的
  修正量应用到两个 Option。快进和 Replay 减速期间仍跳过该路径，避免跳帧造成位置错配。

### 未确认

- **x64 新增补帧诊断显示**（`81b6124`）

  `[Imgui]` 新增 `ShowInterpolationDiagnostics`，默认关闭。开启后，th06nc 和 th06c 的
  信息页显示当前补帧对象数和平均额外帧数，按自机本体、Option、自机弹、敌弹和激光分项
  显示。该诊断显示尚未实机确认。

## 2026-12-07

### 新增

- **x64 新增 th06c（东方红魔乡：原典）支持**（`36b35e9`）

  x64 运行时新增 th06c 的 SHA-256 和文件名识别、独立补丁入口、补帧、Replay 加减速、
  ImGui、诊断和崩溃报告。th06c 代码位于 x64 工程内，不引用 x86 源文件。

- **x64 新增 `FullscreenRefreshRate` 设置**（`36b35e9`）

  `[Option]` 和 ImGui 现在提供全屏刷新率选项：`0` 跟随显示器当前刷新率，`1` 固定
  60Hz，`2` 选取该分辨率下最高的 60 倍数。该选项只影响独占全屏。

### 修复

- **提高 D3D11 交换链和分辨率切换的稳定性**（`36b35e9`）

  交换链创建后先验证 back buffer；`ResizeBuffers` 保留 `ALLOW_TEARING`，失败时释放补丁
  持有的资源后重试一次；屏幕模式切换前释放交换链、ImGui 和 overlay 的设备资源，减少
  重建和退出时访问已卸载 D3D11/DXGI 的机会。

- **修复退出后立即重开失败**（`36b35e9`）

  loader 发现没有可见窗口的旧游戏进程时，先等待它退出再启动新实例。DLL 增加
  `ExitProcess`/`FreeLibrary` 清理，崩溃报告记录进程 ID 和图形模块状态。

## 2026-12-06

### 修复

- **修复 th06nc v1.07b 的 Replay 减速、`/N` 显示和延迟应用 thprac 后的 ImGui 渲染**（`f691356`）

  v1.07b 的输入状态会被回放输入覆盖，原先的减速判定读不到物理低速键。现在在输入任务后
  保存物理动作位，并按 Focus 动作触发减速；v1.07a 也在输入更新后做同样的 Focus 镜像。
  `/N` 改到 HUD 任务 `0x3E600` 返回后绘制。`ToolStateX64` 改为等 thprac 真正接管
  `ON_TICK_CALL` 后再查找 UI 状态，避免在 Replay 中延迟加载 thprac 时提前结束搜索，
  回到主界面后 ImGui 不再显示。

- **修复 th06nc v1.07b 的 Flip Discard 和 AllowTearing 未生效**（`f691356`）

  v1.07b 实际走 Factory2 的 `CreateSwapChainForHwnd`，但游戏描述仍使用 `DISCARD`。补丁
  现在 Hook `0x254FAF` / `0x2724E0`，强制 `FLIP_DISCARD`；旧式 `0x2551DD` 保留为回退。
  `AllowTearing` 同时作用于交换链创建和 Present，实测 `current FLIP_DISCARD 1`、
  `current tearing 1`。

- **x64 启动提示在游戏窗口创建前显示，未识别游戏不再阻止启动**（`5be9733`）

  之前从 `DllMain` 直接弹窗会受加载器锁影响，改为后台线程后又会先让游戏启动。现在拦截游戏
  通过 `GetProcAddress` 解析的 `CreateWindowExA/W`，在真正创建窗口前显示队列消息。未识别
  游戏只提示，不终止进程；哈希不匹配但文件名匹配时显示警告后继续。

### 新增

- **x64 支持 th06nc v1.07b，并接入与 v1.07a 相同的运行时功能**（`f691356`）

  新增 `th06nc v1.07b` 的 SHA-256、文件名回退和按版本选择的地址表，接入 Update、Render、
  Present、Replay 加减速、对象补帧、ImGui、诊断和崩溃报告。v1.07b 的输入任务会保存物理
  动作位，Replay 减速继续跟随游戏内低速移动键。thprac 接管 Update 调用时，补丁把 Focus
  动作位镜像到 thprac 读取的 Shift 字节，由 thprac 负责减速和 `/N` 显示。

- **x64 加载器支持多语言提示、Unicode 多游戏选择和 th06nc v1.07a 文件名回退**（`5be9733`）

  加载器的控制台提示和未找到游戏消息框支持简体中文、日文和英文，游戏列表使用 Unicode
  输出。检测到多个可启动游戏时列出编号并等待选择。哈希不匹配时，`th06nc.exe`、
  `th06nc v1.07a.exe` 和 `th06nc_v1.07a.exe` 可按文件名回退，`th06nc v1.07b.exe` 不会被
  误认成 1.07a。

- **x64 thprac UI 状态增加行为查找回退**（`5be9733`）

  已知 thprac 哈希仍走快速路径。哈希不匹配时，`ToolStateX64` 在 thprac 可写段中收集值为 2
  的 32 位量，在正常 `ScreenFlip` 后过滤为 0，连续三帧后只剩一个候选才启用 UI 重放。
  候选不唯一时保持禁用。该路径不依赖 thprac 版本号或固定 RVA，可覆盖后续保留
  `GameGuiProgress` 状态机的构建。

- **x64 敌弹补帧覆盖生成和消失状态 2–5**（`5be9733`）

  根据 `th06nc` 敌弹更新入口 `0x10870` 的逆向结果，状态 2、3、4、5 分别按速度的
  `1/2`、`1/2.5`、`1/3`、`1/2` 外推；状态 0 继续跳过。这样敌弹在生成和消失阶段也能
  参与补帧，不再只处理状态 1。

### 变更

- **x64 th06nc v1.07a 补齐转场额外帧门控，并统一交换链回退方法**（`e9b3a2b`）

  v1.07a 现在在 Render Task 返回 3、4、5 时设置 `render_chain_transitioned`，跳过该帧的
  额外补帧呈现；普通返回值仍走原来的 `0x3C056` 路径。v1.07a 的 Factory 和 D3D11 设备
  地址也已补上，Legacy 交换链回退会和 v1.07b 一样先尝试 Factory2。诊断日志新增
  `transition gate` 状态。

- **x64 ImGui 文案移除未实现选项，游戏标签改为 th06nc v1.07a**（`5be9733`）

  删除 `BetterRenderPipeline`、`FixBulletPixelSnapping`、`D3D9Ex`、`FullscreenRefreshRate`、
  `ForceRatio_4_3`、`DebugWait`、`CalcFPS`、`AlwaysBlt`、`GameOverride`、`[Window]` 等
  实际未实现的 x64 文案。游戏枚举名和诊断日志版本统一为 `th06nc v1.07a`。

## 2026-12-05

### 新增

- **x64 运行时补齐独立 ImGui 设置界面、配置和 Replay 控制**（`1285864`）

  x64 现在使用自己的 ImGui、文本、编辑器输入、诊断和 Replay 控制，不再借用 x86 源文件。
  配置按 `[Imgui]`、`[Rendering]`、`[Option]` 组织，Flip Discard/tearing 位于补帧设置上方；
  游戏帧率、Replay 快进和减速行带应用按钮，补帧默认跟随刷新率。Replay 快进显示 `xN`，
  减速显示 `/N`，与 thprac 的 th06nc 行为一致。

- **x64 保留补帧边界修正**（`1285864`）

  逻辑帧率高于补帧目标时不按刷新率截断；目标追上逻辑帧率时暂停；速率变化时清零余数；
  单帧额外呈现数量仍受上限约束。这样高逻辑帧率回到正常帧率后不会长时间无法恢复补帧。

### 修复

- **x64 退出时清理 D3D11 并导出 oilp_crash.txt**（`3953bc8`）

  退出阶段先释放 ImGui D3D11 后端、overlay 资源和缓存状态，并在 `d3d11.dll`、`dxgi.dll`
  仍加载时停止 Present Hook 的图形调用，避免模块卸载后的退出崩溃。新增与 x86 类似的
  向量异常处理器，只记录第一次致命异常，并写入异常代码、地址、访问冲突信息、x64 寄存器、
  内存区域、附近代码字节和模块列表。

## 2026-11-12

### 新增

- **《东方红魔乡：新典》x64 运行时支持对象级补帧**（`37a6ad9`）

  `th06nc.exe` 的 x64 运行时现在保持原始 Update Chain 频率，只重复游戏的 Render Chain、
  最终合成和 Present。额外帧复用游戏自身的 D3D11 绘制路径和现有 Present/overlay Hook，
  前后恢复对象及绘制状态；额外 Render/Compose 期间不会执行 Update Chain。

  当前覆盖状态 1 的普通敌弹、自机本体与两个 Option、自机弹和直线激光。敌弹使用当前速度与
  状态系数前移；自机使用当前输入和角色速度表；Option、自机弹及激光使用相邻逻辑帧实测位移，
  并按对象类型、逻辑位置和绘制位置跳变过滤槽位复用。直线激光的角度按最短弧处理。

  时间停止、暂停或对象更新被阻断时，敌弹和激光不会在额外帧中前移。额外最终合成前后会保存
  并恢复游戏自身的 FPS 统计，因此原生 FPS 文本仍显示真实逻辑/主循环帧率。实测日志中主循环
  约 60fps，额外 Render/Compose 期间 Update 次数为 0。

  `[Interpolation]` 支持 x86 版的 `0`、`1`、`-1`、`N`、`*R` 格式，并新增
  `EnemyBullets`、`Lasers`、`PlayerBody`、`PlayerShots` 对象开关。D3D11 交换链可选启用
  `ALLOW_TEARING`，超刷新率提交可影响延迟或撕裂表现。官方 thprac 的 UI 重放状态通过
  `thprac64.dll` 版本表发现；版本不匹配时关闭 UI 重放。

  敌机本体和曲线激光尚未纳入补帧。自机弹发射前的精确空槽 Hook 尚未定位，目前依靠对象状态、
  弹型、逻辑位置和绘制位置守卫处理槽位复用。

## 2026-11-11

### 新增

- **与官方 thprac 同步 GameFPS、Replay 速度和倍率显示**（`e77dfcd`）

  thprac 会接管 th06nc 的 Update 调用和 Replay 加减速。现在检测到 `thprac64.dll` 后，
  GameFPS 跟随 thprac 的帧限制设置，Replay 快速倍率和原生 `xN` 显示交还 thprac；先前固定
  显示 `x8` 的问题已消失。补丁仍读取改键后的低速移动动作，用该动作触发 thprac 的白色 `/N`
  慢放显示，并在 Update Chain 入口统计实际执行的逻辑帧，以便松开低速键后重新定位 BGM。

  已使用官方 thprac 实测：非默认快放倍率显示正确，改键减速和 BGM 回拨有效，两套 overlay
  正常共存，游戏保持 60 FPS。未加载 thprac 时仍使用原有的 `ReplaySlowRate`、
  `ReplayFastRate` 和 `GameFPS` 路径。

## 2026-11-10

### 修复

- **窗口失焦时 overlay 不再消失**（`284d165`）

  游戏窗口失焦后仍会继续渲染和 Present，但 overlay 之前会依据前台窗口检查直接关闭，
  因而切到其他窗口时就消失。现在 overlay 会继续刷新和绘制，Present FPS 与帧处理耗时
  在后台也会更新；`ShowOverlay = 0` 仍会正常关闭 overlay。

## 2026-11-09

### 新增

- **建立独立的 x64 DLL、加载器和配置体系**（`3f2f217`）

  新增 `openinputlagpatch_x64.dll`、`oilp_loader_x64.exe`、版本 SHA-256 识别和全局配置
  `%APPDATA%\ShanghaiAlice\oilp_custom\openinputlagpatch_x64.ini`。加载器支持启动游戏后注入，
  也支持附加到已经运行的受支持进程。

- **x64 运行时保留 GameFPS、Replay 慢放、overlay、控制台和 Flip 模型功能**（`3f2f217`）

  `GameFPS` 接管游戏主循环的帧限制。Replay 播放期间按住左 Shift 会按 `ReplaySlowRate`
  慢放，原生 Replay 标识显示对应倍率，松开后重新对齐 BGM。`ShowOverlay` 在游戏 BackBuffer
  上显示实际 Present 帧率和帧处理耗时，不创建会导致 flip 呈现降级的额外窗口。
  `DebugConsole` 打开调试控制台，`ForceFlipDiscard` 在交换链创建前请求
  `DXGI_SWAP_EFFECT_FLIP_DISCARD`。

- **保留游戏内按 U 导出诊断**（`3f2f217`）

  `oilp_diag.txt` 记录 x64 版本、配置、Hook 状态、交换链模型、Replay 慢放、BGM 回拨、
  自机位置以及最近 300 个游戏帧的运行信息。

- **Replay 减速改为读取游戏自身的低速移动动作**（`2a41c58`）

  补丁不再轮询物理左 Shift，而是在游戏把回放输入写入逻辑状态前保存本帧的实时输入合成结果，
  再用低速移动动作位触发慢放。游戏内改键、多套键位或第三方工具修改低速移动键后仍然有效。

- **新增可配置的 Replay 加速倍率 `ReplayFastRate`**（`2a41c58`）

  默认 `8`，与游戏原版一致；允许 `1` 到 `128`。按住游戏配置的射击键时，原生 Replay 加速
  循环按该倍率执行，左下角 Replay 标识同步显示 `xN`。

### 变更

- **暂时保留 overlay 的原补帧帧率行**（`3f2f217`）

  当前 x64 构建没有补帧，因此该行显示实际 Present FPS，而不是补帧目标帧率。

### 修复

- **修复非默认 `ReplayFastRate` 下启动时高概率崩溃**（`2a41c58`）

  WER 中的旧记录确认同一崩溃也存在于加入倍率功能之前，位置是 overlay 释放 D3D11 COM 对象
  的路径。overlay 资源生命周期现在由独占锁串行化，释放前先清空指针，并且不再在
  `DllMain(PROCESS_DETACH)` 的加载器锁内释放 D3D 对象。以非 8 倍率反复启动已确认正常。

### 移除

- **移除 th06nc x64 补帧及 Render Replay 实现**（`3f2f217`）

  删除对象外推、额外帧、额外 Present、绘制链重放、捕获屏历史保护、D3D11 资源追踪和
  x64 补帧配置。x64 ini 不再读取 `[Interpolation]`。共享 limiter 中保留的补帧入口只供
  原 x86 构建使用，x86 补帧功能不受影响。
