/* SPDX-License-Identifier: GPL-3.0-only */
package dev.lumigtk.app.player

import android.annotation.SuppressLint
import android.content.Context
import android.graphics.Color
import android.graphics.PixelFormat
import android.graphics.Typeface
import android.os.Handler
import android.os.Looper
import android.provider.Settings
import android.text.TextUtils
import android.view.Gravity
import android.view.MotionEvent
import android.view.View
import android.view.WindowManager
import android.widget.LinearLayout
import android.widget.TextView
import dev.lumigtk.app.data.LyricsManager
import dev.lumigtk.app.model.LyricLine
import kotlin.math.abs

/**
 * Android 系统级屏幕悬浮歌词控制器（TYPE_APPLICATION_OVERLAY）：
 * - 直接悬浮于系统桌面及其他应用上层，由 PlaybackService 在后台持续同步进度；
 * - 背景 100% 透明、无底框、无轮廓、无阴影，仅渲染清晰不透明纯歌词文字；
 * - 支持自由拖曳定位（拖动过程不中断播放与歌词刷新）及触摸穿透锁定模式。
 */
object DesktopLyricsOverlay {
        private val mainHandler = Handler(Looper.getMainLooper())

        @Volatile
        private var enabled: Boolean = false

        @Volatile
        private var locked: Boolean = false

        @Volatile
        var onConfigChanged: (() -> Unit)? = null

        @Volatile
        private var appForeground: Boolean = false

        @Volatile
        private var nowPlayingOpen: Boolean = false

        @Volatile
        private var currentTrackPath: String = ""

        @Volatile
        private var currentTitle: String = "LumiGTK"

        @Volatile
        private var currentLyrics: List<LyricLine> = emptyList()

        private var primaryArgb: Int = 0xFFF0F4FF.toInt()
        private var subArgb: Int = 0xFFD8E0F0.toInt()
        private var lastMainText: String = ""
        private var lastSubText: String = ""
        private var lastPosMs: Long = 0L

        private var windowManager: WindowManager? = null
        private var rootView: LinearLayout? = null
        private var mainTv: TextView? = null
        private var subTv: TextView? = null
        private var layoutParams: WindowManager.LayoutParams? = null
        private var attached: Boolean = false
        private var savedX: Int = 0
        private var savedY: Int = -1

        fun hasOverlayPermission(context: Context): Boolean {
                return runCatching {
                        Settings.canDrawOverlays(context.applicationContext)
                }.getOrDefault(false)
        }

        fun isEnabled(): Boolean = enabled

        fun configure(context: Context, enabled: Boolean, locked: Boolean) {
                val appCtx = context.applicationContext
                this.enabled = enabled
                this.locked = locked
                postMain {
                        syncWindowLocked(appCtx)
                        onConfigChanged?.invoke()
                }
        }

        fun setAppState(
                context: Context,
                foreground: Boolean,
                nowPlayingOpen: Boolean,
        ) {
                val appCtx = context.applicationContext
                this.appForeground = foreground
                this.nowPlayingOpen = nowPlayingOpen
                postMain {
                        syncWindowLocked(appCtx)
                }
        }

        fun updateTrackLyrics(
                context: Context,
                trackPath: String,
                title: String,
                lyrics: List<LyricLine>,
        ) {
                val appCtx = context.applicationContext
                currentTrackPath = trackPath
                currentTitle = title.ifBlank { "LumiGTK" }
                currentLyrics = lyrics
                postMain {
                        applyActiveLineLocked(appCtx, lastPosMs)
                }
        }

        fun updateColors(context: Context, primary: Int, sub: Int) {
                val appCtx = context.applicationContext
                val opMain = primary or 0xFF000000.toInt()
                val opSub = sub or 0xFF000000.toInt()
                postMain {
                        if (primaryArgb == opMain && subArgb == opSub) {
                                return@postMain
                        }
                        primaryArgb = opMain
                        subArgb = opSub
                        mainTv?.setTextColor(primaryArgb)
                        subTv?.setTextColor(subArgb)
                        syncWindowLocked(appCtx)
                }
        }

        fun updatePosition(context: Context, positionMs: Long) {
                lastPosMs = positionMs.coerceAtLeast(0L)
                if (!enabled) {
                        return
                }
                val appCtx = context.applicationContext
                postMain {
                        applyActiveLineLocked(appCtx, lastPosMs)
                }
        }

        fun currentTrackPath(): String = currentTrackPath

        fun detachIfBackground() {
                postMain {
                        if (!appForeground) {
                                detachLocked()
                        }
                }
        }

        fun detachAll() {
                postMain {
                        detachLocked()
                }
        }

        private fun postMain(block: () -> Unit) {
                if (Looper.myLooper() == Looper.getMainLooper()) {
                        block()
                } else {
                        mainHandler.post(block)
                }
        }

        private fun shouldBeVisible(appCtx: Context): Boolean {
                if (!enabled || !hasOverlayPermission(appCtx)) {
                        return false
                }
                if (appForeground && nowPlayingOpen) {
                        return false
                }
                return true
        }

        private fun applyActiveLineLocked(appCtx: Context, posMs: Long) {
                var mainTxt = currentTitle.ifBlank { "LumiGTK" }
                var subTxt = ""
                val lines = currentLyrics
                if (lines.isNotEmpty()) {
                        val idx = LyricsManager.activeIndex(lines, posMs)
                        if (idx in lines.indices) {
                                mainTxt = lines[idx].text.ifBlank { mainTxt }
                                subTxt = lines[idx].trans
                        }
                }
                if (mainTxt == lastMainText && subTxt == lastSubText) {
                        return
                }
                lastMainText = mainTxt
                lastSubText = subTxt
                if (!shouldBeVisible(appCtx)) {
                        return
                }
                if (!attached) {
                        syncWindowLocked(appCtx)
                        return
                }
                mainTv?.text = mainTxt
                val stv = subTv
                if (stv != null) {
                        if (subTxt.isNotEmpty()) {
                                stv.text = subTxt
                                stv.visibility = View.VISIBLE
                        } else {
                                stv.text = ""
                                stv.visibility = View.GONE
                        }
                }
        }

        private fun syncWindowLocked(appCtx: Context) {
                if (!shouldBeVisible(appCtx)) {
                        detachLocked()
                        return
                }
                if (!attached) {
                        attachLocked(appCtx)
                } else {
                        val lp = layoutParams ?: return
                        val wm = windowManager ?: return
                        val rv = rootView ?: return
                        val newFlags = computeFlags(locked)
                        if (lp.flags != newFlags) {
                                lp.flags = newFlags
                                runCatching { wm.updateViewLayout(rv, lp) }
                        }
                }
                mainTv?.setTextColor(primaryArgb)
                subTv?.setTextColor(subArgb)
                val mainTxt = lastMainText.ifBlank {
                        currentTitle.ifBlank { "LumiGTK 桌面歌词" }
                }
                mainTv?.text = mainTxt
                val stv = subTv
                if (stv != null) {
                        if (lastSubText.isNotEmpty()) {
                                stv.text = lastSubText
                                stv.visibility = View.VISIBLE
                        } else {
                                stv.text = ""
                                stv.visibility = View.GONE
                        }
                }
        }

        private fun computeFlags(isLocked: Boolean): Int {
                var flags = WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE or
                        WindowManager.LayoutParams.FLAG_NOT_TOUCH_MODAL or
                        WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN
                if (isLocked) {
                        flags = flags or WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE
                }
                return flags
        }

        @SuppressLint("ClickableViewAccessibility")
        private fun attachLocked(appCtx: Context) {
                val wm = appCtx.getSystemService(Context.WINDOW_SERVICE)
                        as? WindowManager ?: return
                val dm = appCtx.resources.displayMetrics
                val density = dm.density
                val maxTextPx = (dm.widthPixels * 0.90f).toInt().coerceAtLeast(240)
                if (savedY < 0) {
                        savedY = (96f * density).toInt()
                }

                val root = LinearLayout(appCtx).apply {
                        orientation = LinearLayout.VERTICAL
                        gravity = Gravity.CENTER_HORIZONTAL
                        setBackgroundColor(Color.TRANSPARENT)
                        elevation = 0f
                        outlineProvider = null
                        val padH = (12f * density).toInt()
                        val padV = (4f * density).toInt()
                        setPadding(padH, padV, padH, padV)
                }

                val tvMain = TextView(appCtx).apply {
                        textSize = 19f
                        typeface = Typeface.DEFAULT_BOLD
                        setTextColor(primaryArgb)
                        setShadowLayer(0f, 0f, 0f, Color.TRANSPARENT)
                        gravity = Gravity.CENTER
                        maxLines = 1
                        ellipsize = TextUtils.TruncateAt.END
                        maxWidth = maxTextPx
                        text = lastMainText.ifBlank {
                                currentTitle.ifBlank { "LumiGTK 桌面歌词" }
                        }
                }
                val tvSub = TextView(appCtx).apply {
                        textSize = 13f
                        typeface = Typeface.DEFAULT
                        setTextColor(subArgb)
                        setShadowLayer(0f, 0f, 0f, Color.TRANSPARENT)
                        gravity = Gravity.CENTER
                        maxLines = 1
                        ellipsize = TextUtils.TruncateAt.END
                        maxWidth = maxTextPx
                        visibility = if (lastSubText.isNotEmpty()) {
                                text = lastSubText
                                View.VISIBLE
                        } else {
                                View.GONE
                        }
                }
                root.addView(tvMain)
                root.addView(tvSub)

                val lp = WindowManager.LayoutParams(
                        WindowManager.LayoutParams.WRAP_CONTENT,
                        WindowManager.LayoutParams.WRAP_CONTENT,
                        WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY,
                        computeFlags(locked),
                        PixelFormat.TRANSLUCENT,
                ).apply {
                        gravity = Gravity.TOP or Gravity.CENTER_HORIZONTAL
                        x = savedX
                        y = savedY
                }

                // 非阻塞触摸拖动：直接更新 WindowManager 坐标，不影响后台播控与歌词同步
                var downRawX = 0f
                var downRawY = 0f
                var startX = 0
                var startY = 0
                var dragging = false
                val slop = (4f * density)

                root.setOnTouchListener { _, ev ->
                        if (locked) {
                                return@setOnTouchListener false
                        }
                        when (ev.actionMasked) {
                                MotionEvent.ACTION_DOWN -> {
                                        downRawX = ev.rawX
                                        downRawY = ev.rawY
                                        startX = lp.x
                                        startY = lp.y
                                        dragging = false
                                        true
                                }
                                MotionEvent.ACTION_MOVE -> {
                                        val dx = ev.rawX - downRawX
                                        val dy = ev.rawY - downRawY
                                        if (!dragging &&
                                                (abs(dx) > slop || abs(dy) > slop)
                                        ) {
                                                dragging = true
                                        }
                                        if (dragging) {
                                                // 动态读取当前屏幕尺寸，适配横竖屏切换与折叠屏展开
                                                val curDm = appCtx.resources.displayMetrics
                                                val curDensity = curDm.density
                                                val maxX = curDm.widthPixels / 2
                                                val maxY = (curDm.heightPixels -
                                                        (56f * curDensity).toInt())
                                                        .coerceAtLeast(0)
                                                lp.x = (startX + dx.toInt())
                                                        .coerceIn(-maxX, maxX)
                                                lp.y = (startY + dy.toInt())
                                                        .coerceIn(0, maxY)
                                                savedX = lp.x
                                                savedY = lp.y
                                                runCatching {
                                                        wm.updateViewLayout(root, lp)
                                                }
                                        }
                                        true
                                }
                                MotionEvent.ACTION_UP,
                                MotionEvent.ACTION_CANCEL -> {
                                        dragging = false
                                        true
                                }
                                else -> false
                        }
                }

                val ok = runCatching {
                        wm.addView(root, lp)
                        true
                }.getOrDefault(false)
                if (ok) {
                        windowManager = wm
                        rootView = root
                        mainTv = tvMain
                        subTv = tvSub
                        layoutParams = lp
                        attached = true
                }
        }

        private fun detachLocked() {
                if (!attached) {
                        return
                }
                val wm = windowManager
                val rv = rootView
                if (wm != null && rv != null) {
                        runCatching { wm.removeViewImmediate(rv) }
                }
                attached = false
                rootView = null
                mainTv = null
                subTv = null
                layoutParams = null
        }
}
