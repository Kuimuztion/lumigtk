# LUMIGTK (Linux)

LUMIGTK: Unique Music & Internet GTK Tracker for Kernels

基于 GTK4、Cairo 与 GStreamer 的原生 Linux 本地音乐播放器，遵循 Material Design 3 Expressive 设计规范，零多余外框模版，原生自适应显示器刷新率。支持导入 B 站、抖音、快手视频链接与多格式本地音频，内置版本化音频体积优化、自定义歌单/收藏体系、全屏沉浸播放页与轻量同步歌词。

> 许可证：`GPL-3.0-only`，详见 [LICENSE](../LICENSE)。版权归 linus trevian 所有。

## 目录结构（单分支 Monorepo）

- `linux/`：Linux 端（GTK4 + GStreamer，当前目录）
- `windows/`：Windows 10/11 原生端（Win32 + Direct2D + Media Foundation）
- `android/`：Android 端（Kotlin + Jetpack Compose + Media3）

## 功能特性

- **三大封面入口首页**：采用 **歌单 / 收藏 / 曲库** 三大封面卡片入口，实时统计曲目数量并支持自动封面回退与自定义入口封面；所有导入曲目统一归入曲库。
- **自定义歌单与我的收藏**：支持新建/改名/删除歌单、自定义圆形封面头像、页内搜索多选加歌、上下调序与独立收藏页；从歌单或收藏起播时播放队列严格按当前列表作用域运行。
- **全屏沉浸播放页与独立 Monet 取色**：
  - 点击底栏封面或歌词行自底向上展开全屏播放页，展示大圆形封面（支持黑胶旋转与点击直接换封面）、**M3 极坐标波浪进度环**（支持沿环拖拽定位与极简圆环切换）、封面柔焦氛围背景与无框居中同步歌词（纯音乐自动让位居中大封面）。
  - 播放页封面动态 Monet 取色与首页/曲库/设置页全局配色严格隔离，互不串色；倍速控制（`0.75x–2.0x`，基于 `scaletempo` 变速不变调）内置于播放页底栏。
- **版本化音频体积优化与封面/缓存清理**：
  - 自动将大体积无损音频转码为高兼容 M4A（支持 `128k / 192k / 256k` 与自动开关），记录已优化指纹避免重复转码。
  - 更换自定义封面时立即删除被替换的旧封面文件，孤立残留封面纳入设置页“清缓存”实时统计与一键清理。
- **轻量歌词与导入增强**：导入视频链接支持起止时间裁剪、自动抓取视频封面与字幕，支持 `.lrc` 本地导入及按需 LRCLIB 在线歌词匹配（免本地 AI 模型）。
- **播放体验与桌面快捷键**：纯随机无放回洗牌袋、单曲库自动续播、记住上次播放位置、睡眠定时关闭、`Ctrl+F` 实时搜索、`Space` 播放/暂停、`Ctrl+←/→` 切歌，以及标准 `GApplication` 动作接口。

## 依赖安装

### Fedora / RHEL

```bash
sudo dnf install gcc make pkgconf-pkg-config gtk4-devel gstreamer1-devel \
	gstreamer1-plugins-base gstreamer1-plugins-good gstreamer1-plugins-bad-free \
	gstreamer1-plugin-libav yt-dlp curl
sudo dnf install ffmpeg        # 需要先启用 RPM Fusion (free)
```

### Arch Linux / Manjaro

```bash
sudo pacman -S --needed base-devel gtk4 gstreamer \
	gst-plugins-base gst-plugins-good gst-plugins-bad gst-libav \
	yt-dlp curl ffmpeg noto-fonts-cjk
```

### Debian / Ubuntu

需要 **GTK >= 4.12**（Debian 13+ / Ubuntu 24.04+）：

```bash
sudo apt update
sudo apt install -y build-essential pkg-config libgtk-4-dev libgstreamer1.0-dev \
	libgstreamer-plugins-base1.0-dev gstreamer1.0-plugins-good \
	gstreamer1.0-plugins-bad gstreamer1.0-plugins-ugly gstreamer1.0-libav \
	gstreamer1.0-pulseaudio gstreamer1.0-alsa fonts-noto-cjk yt-dlp curl ffmpeg
```

## 编译与安装

```bash
make
sudo make install          # 安装二进制、桌面文件与图标，不触碰用户数据
lumigtk
sudo make uninstall        # 卸载
```

## 目录约定

- 音频目录：`~/.config/lumigtk/audio/`（重新编译或安装不会覆盖或删除）
- 封面目录与索引：`~/.config/lumigtk/covers/`、`~/.config/lumigtk/covers.tsv`
- 托管歌词目录：`~/.config/lumigtk/lyrics/`
- 歌单 / 收藏 / 入口封面：`~/.config/lumigtk/playlists.tsv`、`favorites.tsv`、`home_covers.tsv`
- 设置与优化记录：`~/.config/lumigtk/settings.ini`、`track_order.txt`、`audio_opt_state.tsv`
- Cookie（可选）：`~/.config/lumigtk/cookies.txt`（Netscape 格式）

## 图标说明

`data/dev.lumigtk.app.svg` 基于 `gnome-music.svg` 制作，原始图标的授权以其上游来源为准。