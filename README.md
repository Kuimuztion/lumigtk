# LUMIGTK (Android)

LUMIGTK: Unique Music & Internet GTK Tracker for Kernels

面向 Android 8.0+（API 26+）的原生本地音乐播放器，采用 Kotlin + Jetpack Compose + Material Design 3 Expressive + Media3（ExoPlayer / MediaSession）与端侧 `yt-dlp` / `FFmpeg` 构建。支持直接粘贴或分享 B 站、抖音、快手视频链接，在本地离线转码提取无损 FLAC 音频。

> 许可证：`GPL-3.0-only`，详见 [LICENSE](LICENSE)。版权归 linus trevian 所有。

## 分支说明

- `main`：Linux 端（GTK4 + GStreamer）
- `windows`：Windows 10/11 原生端（Win32 + Direct2D + Media Foundation）
- `android`：Android 端（Kotlin + Jetpack Compose + Media3，当前分支）

## 功能特性

- **Material Design 3 Expressive 与 OKLCH Monet 取色**：
  - 支持浅色 / 深色主题切换、5 套内置精选主题色与第 6 个自定义 HSV / HEX 取色盘色球。
  - 支持选择本地图片作为边缘到边缘壁纸，并自动从壁纸提取主色调。
  - 面板不透明度支持平滑实时拖动调节。
- **无损音频播放与后台媒体控制**：
  - 基于 Media3 ExoPlayer，支持通知栏、锁屏与耳机线控切歌，搭配动态波浪进度条（拖动时自动静音寻址）。
  - 支持顺序播放（单曲库时自动连续续播）、列表循环、单曲循环，以及**纯随机遍历**（每轮重新随机洗牌且跨轮不连续重复）。
  - 支持播放倍速（`0.75x` – `2.0x`）、睡眠定时关闭（15 / 30 / 60 分钟）与保持屏幕常亮。
- **视频链接与本地音频导入**：
  - 复制 B 站、抖音、快手链接后点击右上角“导入”，或在对应 App 中直接通过系统“分享”发送到 LumiGTK，端侧自动提取无损 `.flac`。
  - 支持导入本地音频文件、导入 Netscape 格式 `cookies.txt` 以及在线更新端侧 `yt-dlp` 引擎。
- **曲库管理与数据保留**：
  - 长按曲目右侧 `⋮` 按钮即可拖拽调整曲目播放顺序，单击 `⋮` 可重命名、分享或删除曲目。
  - 同签名覆盖安装更新时完整保留全部配置项、壁纸、Cookie 与本地音乐库。

## 开发与编译环境

- Android Studio（或独立 Android SDK + JDK 17+，本项目 Gradle Wrapper 为 `9.9.4`，AGP `9.5.3`）
- Android SDK：Compile SDK 37，Build Tools `36.0.0`，Min SDK 26，Target SDK 36

## 从源码构建

在根目录配置 `local.properties` 指向本机 Android SDK（或设置环境变量 `ANDROID_HOME`）：

```properties
sdk.dir=/path/to/Android/Sdk
```

随后运行 Gradle 任务：

```bash
# 运行单元测试
./gradlew testDebugUnitTest

# 编译 Debug APK
./gradlew assembleDebug

# 编译按 ABI 拆分的签名 APK（arm64-v8a / armeabi-v7a / x86_64 / universal）
./gradlew assembleRelease
```

Windows PowerShell 下将 `./gradlew` 替换为 `.\gradlew.bat` 即可。

## 数据目录约定

- 音频曲库（`.flac` 等）：`Android/data/dev.lumigtk.app/files/audio/`
- 偏好设置与曲目顺序：应用私有 `SharedPreferences`（`lumigtk_settings`）
- 背景壁纸与可选 `cookies.txt`：应用私有内部存储目录
- 临时下载缓存：应用缓存目录（可在设置中一键清理，不影响曲库与配置）

## 使用说明

1. 点击右上角“导入”粘贴 B 站 / 抖音 / 快手链接，或在对应 App 中分享到 LumiGTK。
2. 在曲目列表中单击播放；单击右侧 `⋮` 打开重命名 / 分享 / 删除菜单；长按右侧 `⋮` 上下拖动调整曲目顺序。
3. 在底部控制栏切换播放模式、切歌或拖动波浪进度条。
4. 点击左上角 **LumiGTK** 标题栏区域即可打开设置页，调整主题、自定义取色盘、壁纸、不透明度、倍速、睡眠定时、本地音频导入与 `cookies.txt`。
