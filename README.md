# LUMIGTK

**LUMIGTK**: Unique Music & Internet GTK Tracker for Kernels

面向 **Linux**、**Windows** 与 **Android** 的三端纯原生 Material Design 3 Expressive 本地音乐播放器（零 Electron / 零臃肿跨端运行时），支持 B 站、抖音、快手、YouTube、TikTok 视频链接高速导入与本地多格式音频管理，内置三端隔离的 OKLCH Monet 动态取色、全屏沉浸播放页、极坐标波浪进度环、内容寻址封面去重与四层同步歌词匹配。

> 官方网站与高速直连下载：<https://lumigtk.mikutrive.us.ci>
> 开源许可证：`GPL-3.0-only`，详见 [LICENSE](LICENSE)。版权归 linus trevian 所有。

## 目录结构（单主分支 Monorepo）

本仓库统一在 `main` 分支维护三端完整源代码，并完整保留各平台历史提交与贡献者记录：

| 子目录 | 目标平台 | 原生技术栈 | 详细说明 |
| :--- | :--- | :--- | :--- |
| [`linux/`](linux/) | Linux (Debian / Ubuntu / Fedora / Arch) | C17 + GTK4 + Cairo + GStreamer | [linux/README.md](linux/README.md) |
| [`windows/`](windows/) | Windows 10 / 11 (x64) | C17 + Win32 + Direct2D + DirectWrite + WIC + Media Foundation | [windows/README.md](windows/README.md) |
| [`android/`](android/) | Android 8.0+ (API 26+) | Kotlin + Jetpack Compose + Media3 (ExoPlayer) + MediaCodec | [android/README.md](android/README.md) |

## 核心特性

- **三端纯原生、极致低开销**：空闲/暂停状态彻底停止轮询定时器与渲染循环，接近 `0%` CPU 占用；桌面端自适应显示器原生刷新率（60 / 75 / 120 / 144 / 240Hz），移动端受控 Coil RGB_565 内存缓存与零重组 Canvas 渲染。
- **五平台视频链接高速导入**：支持 **B 站**（原生 DASH 直连快路径）、**抖音**（免 Cookies 原生快路径）、**快手**（免 Cookies 原生快路径）、**YouTube** 与 **TikTok**，支持起止裁剪、自动提取封面/字幕与任意阶段一键取消。
- **全屏沉浸播放页与隔离 Monet 取色**：大圆形唱片旋转封面 + M3 动态极坐标波浪进度环 + 封面柔焦氛围背景 + 无框居中同步歌词；播放页随封面动态取色与主界面配色严格隔离。
- **歌单、收藏、四层歌词与内容寻址去重**：支持自定义歌单、我的收藏、内容哈希（SHA-256）封面自动去重与孤立缓存一键清理；匹配歌词支持视频原字幕、v1.3.0 旧曲目兼容补全、网易云公共歌词库与 LRCLIB 四层回退。

## 快速构建

- **Linux**：`cd linux && make -j$(nproc)`
- **Windows (PowerShell + WinLibs MinGW-W64 UCRT)**：`cd windows && .\build_win.ps1`
- **Android**：`cd android && ./gradlew testDebugUnitTest assembleRelease`
