# SPDX-License-Identifier: GPL-3.0-only
# youtubedl-android 与解压/序列化反射调用保护
-keep class com.yausername.** { *; }
-dontwarn com.yausername.**
-keep class org.apache.commons.compress.** { *; }
-dontwarn org.apache.commons.compress.**
-keep class org.apache.commons.io.** { *; }
-dontwarn org.apache.commons.io.**
-keep class com.fasterxml.jackson.** { *; }
-dontwarn com.fasterxml.jackson.**

# Media3 / ExoPlayer 服务与组件保护（精准保留反射入口，提升 R8 裁剪率）
-keep class dev.lumigtk.app.player.PlaybackService { *; }
-keep class androidx.media3.exoplayer.ExoPlayerImpl { *; }
-keep class androidx.media3.session.MediaSessionService { *; }
-keep class androidx.media3.session.MediaSessionStub { *; }
-keep class androidx.media3.session.MediaControllerImplBase { *; }
-keep class * extends androidx.media3.exoplayer.audio.AudioProcessor { <init>(...); }
-keep class * implements androidx.media3.extractor.Extractor { <init>(...); }
-dontwarn androidx.media3.**

# 避免 R8 针对可选运行时类误报
-dontwarn java.lang.invoke.**
-dontwarn javax.annotation.**
-dontwarn org.codehaus.mojo.animal_sniffer.**
