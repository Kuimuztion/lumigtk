# LUMIGTK (Linux)

LUMIGTK: Unique Music & Internet GTK Tracker for Kernels

基于 GTK4 与 GStreamer 的 Linux 本地音乐播放器，支持从剪贴板导入 B 站、抖音、快手的视频链接，下载后使用 `ffmpeg` 转换为无损 FLAC 音频。

> 许可证：`GPL-3.0-only`，详见 [LICENSE](LICENSE)。

## 分支说明

- `main`：Linux 端（GTK4 + GStreamer，当前分支）
- `windows`：Windows 10/11 原生端（Win32 + Direct2D + Media Foundation）
- `android`：Android 端（Kotlin + Jetpack Compose + Media3）

## 功能特性

- **剪贴板一键导入**：自动从剪贴板文本中识别 B 站、抖音、快手链接，后台调用 `yt-dlp` 与 `ffmpeg` 提取无损 FLAC 音频，并在底部实时显示进度。
- **本地播放控制**：支持顺序播放、列表循环、单曲循环与随机播放；支持上一首、下一首、进度条拖动（拖动时自动静音，松开后从目标位置续播）。
- **曲库管理**：单击曲目播放，右键菜单支持重命名曲目。
- **个性化外观**：支持浅色 / 深色主题切换、自定义背景壁纸（自动提取壁纸主色调配色）、面板不透明度调节，以及导入后自动播放开关。

## 依赖安装

### Fedora / RHEL（推荐）

```bash
sudo dnf install gcc make pkgconf-pkg-config gtk4-devel gstreamer1-devel \
	gstreamer1-plugins-base gstreamer1-plugins-good yt-dlp curl
sudo dnf install ffmpeg        # 需要先启用 RPM Fusion (free)
```

### Arch Linux / Manjaro

```bash
sudo pacman -S --needed base-devel gtk4 gstreamer \
	gst-plugins-base gst-plugins-good yt-dlp curl ffmpeg
```

### Debian / Ubuntu

需要 **GTK ≥ 4.12**（Ubuntu 24.04+、Debian 13+；Debian 12 与 Ubuntu 22.04 自带的 GTK 版本过旧，`make` 会在 `pkg-config` 阶段提示版本不满足）：

```bash
sudo apt update
sudo apt install -y build-essential pkg-config libgtk-4-dev libgstreamer1.0-dev \
	libgstreamer-plugins-base1.0-dev gstreamer1.0-plugins-good yt-dlp curl ffmpeg
```

## 编译与安装

```bash
make
sudo make install          # 安装二进制、桌面文件与图标，不触碰用户数据
lumigtk
sudo make uninstall        # 卸载
```

## 目录约定

- 视频临时文件：每次导入在系统临时目录创建独立的 `lumigtk-XXXXXX/`（权限 0700），导入结束或取消后自动删除
- 音频目录（`.flac`）：`~/.config/lumigtk/audio/`（重新编译或重新安装不会覆盖或删除）
- 设置文件：`~/.config/lumigtk/settings.ini`
- Cookie（可选）：`~/.config/lumigtk/cookies.txt`（Netscape 格式）
- 导入失败日志：`~/.cache/lumigtk/import.log`

## 使用说明

1. 在任意程序中复制包含视频链接的文本（连同标题一起复制即可）。
2. 点击窗口右上角“导入”，程序自动从剪贴板提取链接并转换音频；导入中按钮变为“取消”，失败时会弹出完整错误并写入 `~/.cache/lumigtk/import.log`。
3. 在曲目列表中单击即可播放，右键可重命名曲目（正在播放的曲目重命名时会先停止播放）。
4. 在底部控制栏切换播放模式、切歌或拖动进度条。
5. 点击右下角“设置”可调整主题、壁纸、面板不透明度及导入后自动播放选项。

## 图标说明

`data/dev.lumigtk.app.svg` 基于 `gnome-music.svg` 制作，原始图标的授权以其上游来源为准。
