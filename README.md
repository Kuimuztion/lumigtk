# LUMIGTK (Windows)

LUMIGTK: Unique Music & Internet GTK Tracker for Kernels

面向 Windows 10 / 11 的纯原生本地音乐播放器，使用 C17 + Win32 + Direct2D + DirectWrite + WIC + DWM + Media Foundation 构建，零第三方 GUI DLL。支持导入 B 站、抖音、快手视频链接与多格式本地音频，并内置版本化音频体积优化模块与标准 Windows 安装程序（Inno Setup 6）。

> 许可证：`GPL-3.0-only`，详见 [LICENSE](LICENSE)。版权归 linus trevian 所有。

## 分支说明

- `main`：Linux 端（GTK4 + GStreamer）
- `windows`：Windows 10/11 原生端（Win32 + Direct2D + Media Foundation，当前分支）
- `android`：Android 端（Kotlin + Jetpack Compose + Media3）

## 功能特性

- **纯原生高性能架构**：直接基于 Windows 系统组件与 Media Foundation 解码播放，原生支持 `.m4a` / `.flac` / `.mp3` / `.ogg` / `.opus` / `.wav` / `.aac`，冷启动迅速。
- **版本化音频体积优化引擎（默认开启）**：
  - 启动时会把曲库中的高体积音频优化为高兼容 128 kbps AAC-LC（`.m4a`, `+faststart`），仅在压缩后确实更小（小于原体积 95%）时才替换原文件，不重编码 `.ogg` / `.opus`；如不希望自动转码，可在 `%LOCALAPPDATA%\lumigtk\settings.ini` 的 `[player]` 段写入 `optimize_audio=false` 关闭。
  - 通过 `%LOCALAPPDATA%\lumigtk\audio_opt_state.tsv` 记录已优化曲目的优化模块版本与文件指纹：普通软件更新不重复转码，仅当优化模块版本升级或存在未优化文件时才自动触发；自动避让当前播放曲目并保留自定义曲目顺序。
- **Material Design 3 Expressive 界面**：自绘无边框窗口、半透明标题栏与面板、动态波浪进度条、自绘播放模式与曲目操作浮层菜单及可滚动 4 卡片设置窗口。
- **OKLCH Monet 动态取色与自定义 HSV 色盘**：内置浅色 / 深色模式、5 套精选预设色与第 6 颗彩虹自定义 HSV / HEX 取色球，并支持自定义背景壁纸（PNG / JPG / WebP / BMP）自动取色与流畅不透明度调节。
- **播放队列与体验增强**：
  - 支持顺序播放（单曲库自动续播）、列表循环、单曲循环，以及 **纯随机无放回洗牌袋**（每轮重新随机洗牌、跨轮不连续重复、随机上一首可回溯最多 128 条历史）。
  - 支持播放倍速（`0.75x` – `2.0x`）、睡眠定时关闭（15 / 30 / 60 分钟，状态栏实时倒计时）与保持屏幕常亮。
- **曲库管理与导入**：
  - 鼠标上下拖拽即可调整曲目顺序（自动持久化）；点击行尾 `⋮` 或右键支持重命名、导出音频副本、在资源管理器中定位、上移 / 下移与删除确认。
  - 点击右上角“导入”自动识别剪贴板链接（优先直下纯音频流，完成后自动清理临时文件；无链接或右键时弹出手动导入对话框，并可一键选择本地音频）；导入中按钮显示“取消”，失败会弹出完整错误信息；设置页支持导入/清除 `cookies.txt`、清理临时缓存及后台在线更新 `yt-dlp`。

## 运行与编译依赖

- **运行环境**：Windows 10 / 11（64 位），界面与本地音频播放均基于系统内置组件。
- **在线导入与音频优化依赖**：需要系统 PATH 中存在 `yt-dlp` 与 `ffmpeg`（`curl.exe` 为 Windows 内置）。安装包结束页会自动检测缺失项并提供一键 `winget` 引导安装（或运行安装目录内的 `install_deps.ps1`）。
- **编译与打包环境（仅源码构建时需要）**：WinLibs MinGW-W64 UCRT（`gcc`、`windres`、`mingw32-make`）与 Inno Setup 6（`ISCC.exe`，仅打包安装程序时需要）。

```powershell
winget install BrechtSanders.WinLibs.POSIX.UCRT   # 仅源码编译时需要
winget install JRSoftware.InnoSetup               # 仅打包安装程序时需要
winget install yt-dlp.yt-dlp                      # 仅在线导入链接时需要
winget install Gyan.FFmpeg.Essentials             # 仅在线导入与音频压缩时需要
```

## 从源码编译与打包安装包

```powershell
# 编译优化后的单文件 lumigtk.exe（无控制台窗口）
mingw32-make

# 编译带调试符号的 Debug 版本
mingw32-make DEBUG=1

# 清理构建产物
mingw32-make clean

# 使用 Inno Setup 6 编译标准 Windows 安装程序到 dist\installer\
iscc installer\lumigtk.iss
```

## 目录约定

- 视频临时文件：`%TEMP%\lumigtk\video\`（导入完成后自动清理）
- 音频目录：`%LOCALAPPDATA%\lumigtk\audio\`（重新安装、升级或卸载程序均不会覆盖或删除）
- 设置文件：`%LOCALAPPDATA%\lumigtk\settings.ini`
- 曲目顺序：`%LOCALAPPDATA%\lumigtk\track_order.txt`
- 音频优化状态：`%LOCALAPPDATA%\lumigtk\audio_opt_state.tsv`
- Cookie（可选）：`%LOCALAPPDATA%\lumigtk\cookies.txt`（Netscape 格式）

## 使用说明

1. 复制包含 B 站、抖音或快手链接的文本后点击右上角“导入”（也可直接点击“导入”手动粘贴链接或选择本地音频，右键“导入”直接打开导入对话框）。
2. 在曲目列表中单击播放，按住拖动可调整顺序，点击右侧 `⋮` 或右键打开曲目菜单。
3. 在底部控制栏切换播放模式、切歌或拖动波浪进度条（空格播放/暂停、`Ctrl+V` 快速剪贴板导入、`Esc` 关闭菜单或取消拖拽）。
4. 点击右下角“设置”：调整深浅主题、主题色与自定义色盘、壁纸、不透明度、倍速、睡眠定时、保持屏幕常亮、本地音频导入、临时缓存清理、`cookies.txt` 与 `yt-dlp` 更新。