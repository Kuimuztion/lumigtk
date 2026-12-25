/* SPDX-License-Identifier: GPL-3.0-only */
package dev.lumigtk.app

import android.app.Application
import android.content.ComponentCallbacks2
import coil.Coil
import coil.ImageLoader
import coil.ImageLoaderFactory
import coil.disk.DiskCache
import coil.memory.MemoryCache

/**
 * LumiGTK 应用入口类：
 * 统一配置受控内存上限与 RGB_565 解码的 Coil 图片加载器，
 * 并在后台内存回收回调时释放非活跃图片缓存，显著降低常驻 RAM。
 */
class LumiApplication : Application(), ImageLoaderFactory {
        override fun newImageLoader(): ImageLoader {
                val maxHeap = Runtime.getRuntime().maxMemory()
                val memCapBytes = (maxHeap / 10L)
                        .coerceIn(8L * 1024L * 1024L, 24L * 1024L * 1024L)
                        .toInt()
                return ImageLoader.Builder(this)
                        .memoryCache {
                                MemoryCache.Builder(this)
                                        .maxSizeBytes(memCapBytes)
                                        .build()
                        }
                        .diskCache {
                                DiskCache.Builder()
                                        .directory(cacheDir.resolve("img_cache"))
                                        .maxSizeBytes(24L * 1024L * 1024L)
                                        .build()
                        }
                        .allowRgb565(true)
                        .crossfade(false)
                        .respectCacheHeaders(false)
                        .build()
        }

        @Suppress("DEPRECATION")
        override fun onTrimMemory(level: Int) {
                super.onTrimMemory(level)
                if (level >= ComponentCallbacks2.TRIM_MEMORY_UI_HIDDEN) {
                        Coil.imageLoader(this).memoryCache?.clear()
                }
        }
}
