# 子项目规则

仅本规则中，相对路径的起点为此子工作文件夹。

## 工作文件夹规则

- 需求原文： `.\docs\interpolation.md`，**只读、禁止修改**。
- x86 与 x64 的代码文件保持隔离。x64 工程只引用 `.\openinputlagpatch_x64\` 和
  `.\oilp_loader_x64\` 下的源文件，不直接编译 `.\openinputlagpatch\` 中的文件。
- 参考优先级：云端参考仓库 > 本地参考仓库 > 自行逆向分析
  - 仅在参考仓库内查找不到相关信息时才自行进行逆向，任何新逆向都需要先询问并得到我的允许。
- Github 云端参考仓库：
  - [东方作品还原进度](https://github.com/Ritosa2333/eagler-touhou/blob/e5aa0a25563c4d81cd651f1212c8bdd874c575b3/docs/TOUHOU_PROGRESS.md) （只参考已完成的还原的游戏那一列，通过 Github MCP 访问这些链接指向的仓库）
    - `eagler-touhou` 的源码为网页端游戏而非原版游戏，非特殊要求的情况**不要参考**。
- 本地参考仓库（只用来参考 / 查常量，**不要修改**）：
  - `E:\东方MotionSmoothing相关\Github\rueee-thprac`
- 逆向工程文件夹（只用来参考 / 查常量，**除了 IDA 产物和逆向笔记，不要修改文件**）：`E:\东方MotionSmoothing相关\IDA逆向`
  - 逆向笔记（以 th15 为例）：`E:\东方MotionSmoothing相关\_analysis\th15\th15_interp_notes.md`，逆向结论往这里追加。边逆向边记录，有新结论就往里记，不要一次性全部逆向完才记。如果遇到权限问题可以直接越权写。
  - 使用 `ida-sequential` 技能来操控 IDA，使用 `idapython` 技能通过 `ida-mcp` 进行逆向。
  - IDA 目录：`D:\IDA_Pro_v8.3_Portable\ida.exe`
    - 若需要逆向的程序是 64 位程序，使用 `D:\IDA_Pro_v8.3_Portable\ida64.exe`。
  - 使用 `math-mcp` 提高逆向精度。

## 构建 / 部署 / 实测流程

- 构建：在此子工作文件夹执行
```
& 'E:\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe' openinputlagpatch.sln /m /p:Configuration=Release /v:minimal /nologo
```
- x64 Release 构建：
```
& 'E:\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe' openinputlagpatch.sln /m /p:Configuration=Release /p:Platform=x64 /v:minimal /nologo
```
- x64 Developer 构建：
```
& 'E:\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe' openinputlagpatch.sln /m /p:Configuration=Developer /p:Platform=x64 /v:minimal /nologo
```
- `.\build\` 放 x86 产物、中间文件和测试构建：`openinputlagpatch.dll`、`oilp_loader.exe`以及 pdb / lib / exp。
- `.\build\x64\` 放 x64 产物：`openinputlagpatch_x64.dll`、`oilp_loader_x64.exe`以及 pdb。
- `.\build\x64\developer\openinputlagpatch_x64.dll` 放 x64 Developer 产物，不进入发布包。
- x86 游戏使用 `oilp_loader.exe` 和 `openinputlagpatch.dll`；x64 游戏使用
  `oilp_loader_x64.exe` 和 `openinputlagpatch_x64.dll`。
- 不要由 AI 启动游戏，让用户自己部署、启动和测试。
- 例如：th15 的目录：`E:\东方MotionSmoothing相关\原版游戏\[th15] 东方绀珠传 (汉化版+日文版)\`
- 用户实测后按 `导出日志快捷键` 会在游戏目录导出 `oilp_diag.txt`。先看这个文件再下结论，不要凭猜测下判断。

## 发布规则

- `.\docs\CHANGELOG\`：只放更新记录。
  - `CHANGELOG.en.md` / `CHANGELOG.zh-CN.md` / `CHANGELOG.ja.md`（中英日三版）：等用户确认功能没问题之后才写。只记录已经在游戏里实测确认的改动，标题用 `- **一句话**（`commit`）`，正文分段讲「为什么」，结尾要写清还没做的部分。
  - `CHANGELOG_x64.en.md` / `CHANGELOG_x64.zh-CN.md` / `CHANGELOG_x64.ja.md`（中英日三版）：x64 部分单独记录，写法和等待实测确认的时机与 x86 版相同。
- `Non-AI-CHANGELOG.zh-CN.md` 由人工书写。未经用户明确允许，AI 严禁改动。
- `Non-AI-CHANGELOG.en.md` 与 `Non-AI-CHANGELOG.ja.md` 由 AI 维护，只翻译 `Non-AI-CHANGELOG.zh-CN.md` 的内容。严禁增删、改写、纠正或补充原文；发现原文有疑问时先向用户确认。
- `.\Release\` 只放发布相关：`x86\`、`x64\`、发布 zip，以及文档与打 zip 用的暂存目录。
  - `x86\` 放 `openinputlagpatch.dll` 与 `oilp_loader.exe`。
  - `x64\` 放 `openinputlagpatch_x64.dll` 与 `oilp_loader_x64.exe`。
  - `RELEASE_NOTES_v<ver>.md`：写「v<ver> 改动 / 安装 / 配置 / 校验」，作为 GitHub release 的正文，**不进压缩包**。
  - `UPDATES&USAGES_v<ver>.md`：就是 `RELEASE_NOTES_v<ver>.md` 去掉「校验」那一节，**进压缩包**。
  - `RELEASE_NOTES_v<ver>.md` `UPDATES&USAGES_v<ver>.md` 都是三段 `<details>`（依次为 `简体中文 / Simplified Chinese`、`日本語 / Japanese` 与 `English / 英文`），标题形如 `# OpenInputLagPatch - Motion Smoothing v1.7（简体中文）` / `# OpenInputLagPatch - Motion Smoothing v1.7（日本語）` / `# OpenInputLagPatch - Motion Smoothing v1.7`，正文小节的写法参考 `.\Release\UPDATES&USAGES_v1.14.md`。「改动」内容必须取自 `.\docs\CHANGELOG\Non-AI-CHANGELOG.zh-CN.md` 的对应版本，x86 和 x64 的改动都由用户手动记录。AI 不自行补写更新内容；若人工版缺少该版本记录，先在对话中列出本次更新内容，等用户写入人工版后再继续生成发布文档。「安装、配置、校验」等其它发布信息可单独维护。
  - `dist\`：暂存目录。发布 zip 的根目录保持同样的平铺结构，`UPDATES&USAGES_v<ver>.md` 与两个文件夹同级，`x86\` 和 `x64\` 内不再套目录。
```
dist\
  x86\
    openinputlagpatch.dll
    oilp_loader.exe
  x64\
    openinputlagpatch_x64.dll
    oilp_loader_x64.exe
  UPDATES&USAGES_v<ver>.md
```
  - `OpenInputLagPatch-<变体>_v<ver>_<日期>_<commit>.zip`：发布 zip，示例名称 `OpenInputLagPatch-NoMS_v1.6_2026-10-08_679e118.zip`（`NoMS` = 不含补帧的版本；`MS` = 补帧版）。
    - 发布 zip 的根目录只放 `x86\`、`x64\` 与 `UPDATES&USAGES_v<ver>.md`。
- commit 信息用**长说明**，写清补帧的实现进展与「为什么」，不是 changelog。
- tag 由用户自己打，历史上是 `v1.4`、`v1.5`、`V1.6`（大小写不一致）。

## ImGui 文本编辑

### Developer 构建

- Developer 定义 `OILP_UI_TEXT_EDITOR`，产物在 `.\build\developer\openinputlagpatch.dll`，不要放进 `.\Release\` 或发布 zip。
- Developer 里默认 `[Developer] TextEditor = 1`。要临时关闭，把它设为 0 后重启；Release 忽略这个键。
- Developer 的文本覆盖保存在 `%APPDATA%\ShanghaiAlice\oilp_custom\ui_text.ini`，按 `[zh]`、`[en]`、`[ja]` 分节。
- x64 Developer 定义 `OILP_UI_TEXT_EDITOR`，产物在 `.\build\x64\developer\openinputlagpatch_x64.dll`，不要放进 `.\Release\` 或发布 zip。
- x64 Developer 的文本覆盖保存在 `%APPDATA%\ShanghaiAlice\oilp_custom\ui_text_x64.ini`，默认由 `[Imgui] DeveloperTextEditor = 1` 开启。
- Developer 构建：在此子工作文件夹执行
```
& 'E:\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe' openinputlagpatch.sln /m /p:Configuration=Developer /v:minimal /nologo
```

### Release 构建

- Release 不定义 `OILP_UI_TEXT_EDITOR`。`ui_text_editor.cpp` 不参与编译，编辑窗口、`Ctrl+Shift+E`、保存和重置代码不会进入 DLL。发布只使用 Release。
- Release 不读取 `%APPDATA%\ShanghaiAlice\oilp_custom\ui_text.ini`。发布前在此子工作文件夹执行 `powershell -NoProfile -ExecutionPolicy Bypass -File tools\bake_ui_text.ps1`，把当前 ini 生成到 `.\openinputlagpatch\ui_text_baked.inc`，再构建 Release；文本会编译进 DLL。
- x64 Release 不读取 `ui_text_x64.ini`。发布前执行 `powershell -NoProfile -ExecutionPolicy Bypass -File tools\bake_ui_text_x64.ps1`，把当前 x64 ini 生成到 `.\openinputlagpatch_x64\ui_text_baked_x64.inc`，再构建 x64 Release。
- 发布前检查 Release DLL 不含 `UI text editor (Developer)`、`Ctrl+Shift+E`、`Saved to ui_text.ini` 等编辑器字符串，并实际启动一次确认没有编辑入口。

### 运行说明

- thprac 启动时会用 `ImmAssociateContext(hwnd, 0)` 关掉 IME；编辑窗口打开时重新建立上下文，关闭时恢复原状。中文输入走 `WM_IME_COMPOSITION` 的 `GCS_RESULTSTR`。
- 编辑器打开时 `editor_input.cpp` 会把 DirectInput 键盘状态清零，防止打字触发游戏按键；IME 提交后短暂屏蔽同一按键的 ANSI `WM_CHAR` 回显，避免多出标点或乱码。
- 默认文案在 `imgui_overlay.cpp` 的 `kStrings`、`kOptionName`、`kOptionHelp` 和选项数组里。运行时编辑和文本文件只覆盖这些默认值，不改代码。
