# LUMIGTK (Android)

LUMIGTK: Unique Music & Internet GTK Tracker for Kernels

基于 Kotlin + Jetpack Compose + Material Design 3 Expressive + Media3（ExoPlayer）构建的原生 Android 本地音乐播放器，内置 Android 原生硬件 `MediaCodec` / `MediaMuxer` 音频体积优化（零 FFmpeg 二进制，配合 R8 代码与资源裁剪显著减小 APK 体积）。支持直接粘贴或分享 B 站、抖音、快手视频链接与多格式本地音频。

> 许可证：`GPL-3.0-only`，详见 [LICENSE](../LICENSE)。版权归 linus trevian 所有。

## 目录结构（单分支 Monorepo）

- `linux/`：Linux 端（GTK4 + GStreamer）
- `windows/`：Windows 10/11 原生端（Win32 + Direct2D + Media Foundation）
- `android/`：Android 端（Kotlin + Jetpack Compose + Media3，当前目录）

## 功能特性

- **三大封面入口首页与歌单 / 收藏体系**：首页以 **歌单 / 收藏 / 曲库** 三大 M3 Expressive 封面卡片展示，支持自定义入口封面、新建/改名/删除歌单、点击歌单头像直接换封面、页内搜索多选加歌、长按 `⋮` 拖拽调序与独立收藏页，列表每首曲目均展示圆形封面头像。
- **全屏沉浸播放页与无框通透设计**：
  - 点击底栏封面或歌词行自底向上丝滑展开全屏播放页，中央展示大圆形封面（支持黑胶旋转与点击直接更换）及 **M3 极坐标波浪进度环**（支持沿环拖拽定位与极简圆环切换）。
  - 播放页以歌曲封面生成柔焦氛围背景，并独立提取封面 Monet 动态配色（与首页/曲库/设置页配色严格隔离）；取消列表、底栏与歌词多余外框模版，歌词居中平滑滚动，倍速调节（`0.75x–2.0x`）整合至播放页底栏胶囊。
- **轻量体积、原生转码与封面清理**：
  - 使用 Android 8.0+ 系统原生 `MediaExtractor` + `MediaCodec` + `MediaMuxer` 进行音频裁剪与增量 M4A 压缩（支持 `128k / 192k / 256k` 码率切换与自动开关），已优化曲目不重复转码。
  - 视频导入自动抓封面与平台字幕，本地音频提取内嵌封面，支持本地 `.lrc` 导入及按需 LRCLIB 在线匹配；更换自定义封面时立即删除旧封面文件，孤立封面纳入设置页“清缓存”实时统计与一键清理。
- **后台媒体控制与无损升级**：基于 Media3 ExoPlayer 支持通知栏/锁屏封面与线控切歌、纯随机无放回洗牌袋、单曲自动续播、记住上次播放位置、睡眠定时与屏幕常亮；同签名覆盖安装完整保留全部配置、壁纸、封面、歌单、收藏与音乐库。

## 开发与编译环境

- Android Studio（或独立 Android SDK + JDK 17+，Gradle Wrapper `9.9.4`，AGP `9.5.3`）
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

# 编译开启 R8 裁剪、按 ABI 拆分的 APK（arm64-v8a / armeabi-v7a / x86_64）
./gradlew assembleRelease
```

根目录存在 `keystore.properties` 时优先使用该密钥签名；未提供时回退至 debug 签名，便于本地构建与兼容覆盖安装。

## 数据目录约定

- 音频曲库：`Android/data/dev.lumigtk.app/files/audio/`
- 偏好设置与曲目顺序：应用私有 `SharedPreferences`（`lumigtk_settings`）
- 封面 / 歌词 / 歌单 / 收藏 / 优化状态：应用私有内部存储（`covers/`、`lyrics/`、`playlists.json`、`favorites.json`、`home_covers.json`、`audio_opt_state.tsv`）
- 临时下载缓存：应用缓存目录（可在设置中一键清理，不影响曲库与配置）