# LUMIGTK (Windows)

LUMIGTK: Unique Music & Internet GTK Tracker for Kernels

面向 Windows 10 / 11 的纯原生本地音乐播放器，使用 C17 + Win32 + Direct2D + DirectWrite + WIC + DWM + Media Foundation 构建，零第三方 GUI DLL，编译产物为单个轻量独立可执行文件 `lumigtk.exe`。支持从剪贴板导入 B 站、抖音、快手的视频链接，并调用 `yt-dlp` 与 `ffmpeg` 提取无损 FLAC 音频。

> 许可证：`GPL-3.0-only`，详见 [LICENSE](LICENSE)。

## 分支说明

- `main`：Linux 端（GTK4 + GStreamer）
- `windows`：Windows 10/11 原生端（Win32 + Direct2D + Media Foundation，当前分支）
- `android`：Android 端（Kotlin + Jetpack Compose + Media3）

## 功能特性

- **纯原生高性能架构**：直接基于 Windows 系统组件与 Media Foundation 原生解码 FLAC，冷启动迅速，无外置运行时依赖。
- **Material Design 3 Expressive 界面**：采用自绘无边框窗口、半透明标题栏与面板、动态波浪进度条、自绘播放模式下拉菜单及圆润胶囊按钮。
- **OKLCH Monet 动态取色**：内置浅色 / 深色主题与精选主题色，也可设置自定义背景壁纸（支持 PNG / JPG / WebP / BMP），自动从壁纸提取主色调并保证文本对比度。
- **剪贴板导入转无损 FLAC**：复制包含 B 站、抖音、快手链接的文本后点击“导入”，自动解析并在底部显示下载与转码进度。
- **本地播放与曲库管理**：支持顺序播放、列表循环、单曲循环、随机播放；支持进度条拖动静音寻址、右键重命名曲目、一键打开本地音频目录以及设置导入后自动播放。

## 运行与编译依赖

- **运行环境**：Windows 10 / 11（64 位），音频与界面均基于系统内置组件。
- **视频导入依赖（仅导入链接时需要）**：需要系统 PATH 中存在 `yt-dlp` 与 `ffmpeg`（`curl.exe` 为 Windows 内置）。
- **编译环境（仅源码编译时需要）**：WinLibs MinGW-W64 UCRT（提供 `gcc`、`windres`、`mingw32-make`）。

```powershell
winget install BrechtSanders.WinLibs.POSIX.UCRT   # 仅编译时需要
winget install yt-dlp.yt-dlp                      # 仅导入视频链接时需要（可随附 ffmpeg）
winget install Gyan.FFmpeg                        # 若系统尚未安装 ffmpeg
```

## 从源码编译

```powershell
# 编译优化后的单文件 lumigtk.exe（无控制台窗口）
mingw32-make

# 编译带调试符号的 Debug 版本
mingw32-make DEBUG=1

# 清理构建产物
mingw32-make clean

# 编译并整理便携目录到 dist\lumigtk\
powershell -ExecutionPolicy Bypass -File .\build_win.ps1 -Package
```

## 目录约定

- 视频临时文件：`%TEMP%\lumigtk\video\`
- 音频目录（`.flac`）：`%LOCALAPPDATA%\lumigtk\audio\`（重新编译或更新程序不会覆盖或删除）
- 设置文件：`%LOCALAPPDATA%\lumigtk\settings.ini`
- Cookie（可选）：`%LOCALAPPDATA%\lumigtk\cookies.txt`（Netscape 格式）

## 使用说明

1. 在浏览器或其它应用中复制包含 B 站、抖音或快手链接的文本（连同标题一起复制即可）。
2. 点击窗口右上角“导入”，程序自动从剪贴板提取链接并下载转换为无损 FLAC 音频。
3. 在曲目列表中单击即可播放，右键可重命名曲目。
4. 在底部控制栏切换播放模式、上一首 / 下一首或拖动波浪进度条。
5. 点击右下角“设置”：切换浅色 / 深色模式、选择动态主题色或背景壁纸、调节面板不透明度、设置导入后自动播放，或一键打开本地歌曲目录。
