# LUMIGTK (Windows)

LUMIGTK: Unique Music & Internet GTK Tracker for Kernels

面向 Windows 10 / 11 的纯原生本地音乐播放器，使用 C17 + Win32 + Direct2D + DirectWrite + WIC + DWM + Media Foundation 构建，零第三方 GUI DLL。支持导入 B 站、抖音、快手视频链接与多格式本地音频，内置版本化音频体积优化、自定义歌单/收藏体系、全屏沉浸播放页、原生 SMTC 系统媒体控制、自适应高刷渲染与标准 Windows 安装程序（Inno Setup 6）。

> 许可证：`GPL-3.0-only`，详见 [LICENSE](../LICENSE)。版权归 linus trevian 所有。

## 目录结构（单分支 Monorepo）

- `linux/`：Linux 端（GTK4 + GStreamer）
- `windows/`：Windows 10/11 原生端（Win32 + Direct2D + Media Foundation，当前目录）
- `android/`：Android 端（Kotlin + Jetpack Compose + Media3）

## 功能特性

- **纯原生高刷低占用架构**：基于 Win32 + Direct2D + DirectWrite + WIC + Media Foundation，自动检测当前显示器最高刷新率（75Hz / 120Hz / 144Hz / 240Hz 等）并采用高精度等待定时器协同渲染；全异步 LRU 缩略图解码、零全屏离屏层 GPU 绘制，暂停/最小化时近 `0%` CPU 占用。
- **三大封面入口首页与歌单 / 收藏体系**：首页以 **歌单 / 收藏 / 曲库** 三大 M3 Expressive 封面卡片展示，支持自定义入口封面、新建/改名/删除歌单、页内搜索多选加歌、拖拽调序与独立收藏页，列表每首曲目均展示圆形封面头像。
- **全屏沉浸播放页与无框通透视觉**：
  - 点击底栏封面或歌词行自底向上展开全屏播放页，配备大圆形封面（支持黑胶旋转与点击直接更换）、**M3 极坐标波浪进度环**（支持沿环拖拽定位）、封面柔焦氛围背景与居中无框同步歌词。
  - 播放页封面动态 Monet 取色仅作用于播放页，与首页/曲库/设置页全局配色严格隔离；倍速控制（`0.75x–2.0x`）整合至播放页底栏胶囊。
- **版本化音频体积优化与封面清理**：默认增量将无损音频优化为高兼容 AAC-LC M4A（支持 `128k / 192k / 256k` 及自动开关），已优化曲目不重复转码；更换自定义封面时立即解绑句柄并删除旧封面，孤立封面文件纳入设置页“清缓存”实时统计与一键清理。
- **轻量歌词与导入增强**：支持视频导入起止时间裁剪、自动抓封面与平台字幕、本地 `.lrc` 导入及按需 LRCLIB 在线歌词匹配（免本地 AI 模型）。
- **桌面深度集成**：支持 Windows 原生 **SMTC 系统媒体控制**（锁屏/媒体键同步）、系统托盘常驻、全局与窗内快捷键、`Ctrl+F` 实时搜索、窗口置顶、睡眠定时关闭与上次播放位置记忆。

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

# 编译并生成标准便携包与 Windows 安装程序到 dist\installer\
.\build_win.ps1 -Clean -Package
iscc installer\lumigtk.iss
```

## 目录约定

- 视频临时文件：`%TEMP%\lumigtk\video\`（导入完成后自动清理）
- 音频目录：`%LOCALAPPDATA%\lumigtk\audio\`（重新安装、升级或卸载程序均不会覆盖或删除）
- 封面目录与索引：`%LOCALAPPDATA%\lumigtk\covers\`、`covers.tsv`
- 托管歌词目录：`%LOCALAPPDATA%\lumigtk\lyrics\`
- 歌单 / 收藏 / 入口封面：`%LOCALAPPDATA%\lumigtk\playlists.tsv`、`favorites.tsv`、`home_covers.tsv`
- 设置与优化状态：`%LOCALAPPDATA%\lumigtk\settings.ini`、`track_order.txt`、`audio_opt_state.tsv`
- Cookie（可选）：`%LOCALAPPDATA%\lumigtk\cookies.txt`（Netscape 格式）