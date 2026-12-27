/* SPDX-License-Identifier: GPL-3.0-only */
package dev.lumigtk.app.player

import dev.lumigtk.app.model.PlayMode
import dev.lumigtk.app.model.TrackItem
import kotlin.random.Random

/**
 * 纯随机遍历与播放队列导航器（线程安全、可独立单元测试）：
 * - 随机播放（SHUFFLE）：采用无放回 Fisher-Yates 洗牌袋，完整遍历一轮后
 *   重新生成全新的独立随机序列，且跨轮边界绝不连续重复同一首曲目。
 * - 单曲曲库特例：当曲库仅有 1 首曲目时，无论顺序/循环/单曲/随机模式，
 *   自然播完或切歌均自动重播，避免默认顺序模式下播完即停。
 */
class QueueNavigator(private val random: Random = Random.Default) {
        private val lock = Any()
        private var tracks: List<TrackItem> = emptyList()
        private var allTracks: List<TrackItem> = emptyList()
        private var mode: PlayMode = PlayMode.SEQUENTIAL
        private var currentPath: String = ""
        private var resumePath: String = ""
        private val shuffleBag = ArrayDeque<String>()
        private val shuffleHistory = ArrayDeque<String>()
        private val upNext = ArrayDeque<String>()

        fun updateLibraryLookup(libraryTracks: List<TrackItem>) {
                synchronized(lock) {
                        allTracks = libraryTracks
                        val libValid = libraryTracks.mapTo(HashSet()) { it.path }
                        val scopeValid = tracks.mapTo(HashSet()) { it.path }
                        upNext.removeAll { it !in scopeValid && it !in libValid }
                }
        }

        fun updateTracks(newTracks: List<TrackItem>) {
                synchronized(lock) {
                        tracks = newTracks
                        val valid = newTracks.mapTo(HashSet()) { it.path }
                        val libValid = allTracks.mapTo(HashSet()) { it.path }
                        shuffleBag.removeAll { it !in valid }
                        shuffleHistory.removeAll { it !in valid }
                        upNext.removeAll { it !in valid && (allTracks.isEmpty() || it !in libValid) }
                        if (currentPath.isNotEmpty() && currentPath !in valid) {
                                currentPath = ""
                        }
                        if (resumePath.isNotEmpty() && resumePath !in valid) {
                                resumePath = ""
                        }
                }
        }

        fun playNext(path: String): Boolean = synchronized(lock) {
                if (path.isEmpty() || upNext.size >= 256) return false
                upNext.addFirst(path)
                true
        }

        fun enqueue(path: String): Boolean = synchronized(lock) {
                if (path.isEmpty() || upNext.size >= 256) return false
                upNext.addLast(path)
                true
        }

        fun upNextSnapshot(): List<String> = synchronized(lock) { upNext.toList() }

        fun removeUpNext(index: Int) = synchronized(lock) {
                if (index in upNext.indices) upNext.removeAt(index)
        }

        fun clearUpNext() = synchronized(lock) { upNext.clear() }

        fun setPlayMode(newMode: PlayMode) {
                synchronized(lock) {
                        if (mode == newMode) {
                                return
                        }
                        mode = newMode
                        if (newMode == PlayMode.SHUFFLE) {
                                resetShuffleBagLocked(exclude = currentPath)
                        }
                }
        }

        fun getPlayMode(): PlayMode = synchronized(lock) { mode }

        fun getTracks(): List<TrackItem> = synchronized(lock) { tracks }

        fun getCurrentPath(): String = synchronized(lock) { currentPath }

        /**
         * 记录用户主动选播某首曲目，同步更新随机历史与剩余未播袋。
         */
        fun onTrackSelected(path: String) {
                synchronized(lock) {
                        if (currentPath.isNotEmpty() && currentPath != path) {
                                pushHistoryLocked(currentPath)
                        }
                        currentPath = path
                        if (tracks.any { it.path == path }) {
                                resumePath = ""
                        }
                        shuffleBag.remove(path)
                }
        }

        /**
         * 计算下一首曲目路径。
         * @param naturalEnd true 表示当前曲目自然播完；false 表示用户主动点击下一首。
         * @return 下一首曲目路径；仅在多曲目顺序播放到达末尾时返回 null。
         */
        fun nextTrack(naturalEnd: Boolean): TrackItem? {
                synchronized(lock) {
                        return nextTrackLocked(naturalEnd)
                }
        }

        /**
         * 计算上一首曲目路径。
         */
        fun prevTrack(): TrackItem? {
                synchronized(lock) {
                        return prevTrackLocked()
                }
        }

        private fun nextTrackLocked(naturalEnd: Boolean): TrackItem? {
                val list = tracks
                if (list.isEmpty()) {
                        return null
                }
                if (!(naturalEnd && mode == PlayMode.REPEAT_ONE)) {
                        while (upNext.isNotEmpty()) {
                                val head = upNext.removeFirst()
                                val item = list.firstOrNull { it.path == head }
                                if (item != null) {
                                        resumePath = ""
                                        return moveToLocked(item)
                                }
                                val extItem = allTracks.firstOrNull { it.path == head }
                                if (extItem != null) {
                                        if (resumePath.isEmpty() &&
                                                list.any { it.path == currentPath }
                                        ) {
                                                resumePath = currentPath
                                        }
                                        return moveToLocked(extItem)
                                }
                        }
                }
                // 单曲曲库：任意模式下自然播完或切歌均持续重播
                if (list.size == 1) {
                        resumePath = ""
                        currentPath = list[0].path
                        return list[0]
                }
                val rawCurIdx = list.indexOfFirst { it.path == currentPath }
                val curIdx = if (rawCurIdx >= 0) {
                        rawCurIdx
                } else if (resumePath.isNotEmpty()) {
                        list.indexOfFirst { it.path == resumePath }
                } else {
                        -1
                }
                resumePath = ""
                return when (mode) {
                        PlayMode.REPEAT_ONE ->
                                nextRepeatOneLocked(list, curIdx, naturalEnd)
                        PlayMode.SEQUENTIAL -> nextSequentialLocked(list, curIdx)
                        PlayMode.LOOP -> nextLoopLocked(list, curIdx)
                        PlayMode.SHUFFLE -> nextShuffleLocked()
                }
        }

        private fun nextRepeatOneLocked(
                list: List<TrackItem>,
                curIdx: Int,
                naturalEnd: Boolean,
        ): TrackItem {
                if (naturalEnd && curIdx >= 0) {
                        return list[curIdx]
                }
                val nxt = (curIdx + 1) % list.size
                return moveToLocked(list[nxt])
        }

        private fun nextSequentialLocked(
                list: List<TrackItem>,
                curIdx: Int,
        ): TrackItem? {
                if (curIdx < 0) {
                        return moveToLocked(list[0])
                }
                if (curIdx + 1 < list.size) {
                        return moveToLocked(list[curIdx + 1])
                }
                return null
        }

        private fun nextLoopLocked(
                list: List<TrackItem>,
                curIdx: Int,
        ): TrackItem {
                val nxt = if (curIdx < 0) 0 else (curIdx + 1) % list.size
                return moveToLocked(list[nxt])
        }

        private fun prevTrackLocked(): TrackItem? {
                val list = tracks
                if (list.isEmpty()) {
                        return null
                }
                if (list.size == 1) {
                        currentPath = list[0].path
                        return list[0]
                }
                if (mode == PlayMode.SHUFFLE) {
                        return prevShuffleLocked(list)
                }
                val curIdx = list.indexOfFirst { it.path == currentPath }
                val wrap = mode == PlayMode.LOOP || mode == PlayMode.REPEAT_ONE
                val prevIdx = when {
                        curIdx < 0 -> 0
                        curIdx > 0 -> curIdx - 1
                        wrap -> list.lastIndex
                        else -> 0
                }
                currentPath = list[prevIdx].path
                return list[prevIdx]
        }

        private fun prevShuffleLocked(list: List<TrackItem>): TrackItem? {
                while (shuffleHistory.isNotEmpty()) {
                        val prevPath = shuffleHistory.removeLast()
                        val hit = list.firstOrNull { it.path == prevPath }
                        if (hit != null && hit.path != currentPath) {
                                currentPath = hit.path
                                return hit
                        }
                }
                return nextShuffleLocked()
        }

        private fun moveToLocked(target: TrackItem): TrackItem {
                if (currentPath.isNotEmpty() && currentPath != target.path) {
                        pushHistoryLocked(currentPath)
                }
                currentPath = target.path
                return target
        }

        private fun nextShuffleLocked(): TrackItem? {
                val list = tracks
                if (list.isEmpty()) {
                        return null
                }
                if (shuffleBag.isEmpty()) {
                        refillFreshRoundLocked(lastPlayed = currentPath)
                }
                while (shuffleBag.isNotEmpty()) {
                        val nextPath = shuffleBag.removeFirst()
                        val item = list.firstOrNull { it.path == nextPath }
                        if (item != null) {
                                return moveToLocked(item)
                        }
                }
                return moveToLocked(list[0])
        }

        private fun resetShuffleBagLocked(exclude: String) {
                shuffleBag.clear()
                val pool = tracks.map { it.path }
                        .filter { it != exclude }
                        .toMutableList()
                fisherYatesShuffle(pool)
                shuffleBag.addAll(pool)
        }

        private fun refillFreshRoundLocked(lastPlayed: String) {
                shuffleBag.clear()
                val pool = tracks.map { it.path }.toMutableList()
                fisherYatesShuffle(pool)
                // 跨轮边界防连续重复：若新一轮首曲与刚结束的曲目相同，随机与后续互换
                if (pool.size > 1 && pool[0] == lastPlayed) {
                        val swapIdx = random.nextInt(1, pool.size)
                        val tmp = pool[0]
                        pool[0] = pool[swapIdx]
                        pool[swapIdx] = tmp
                }
                shuffleBag.addAll(pool)
        }

        private fun fisherYatesShuffle(list: MutableList<String>) {
                for (i in list.lastIndex downTo 1) {
                        val j = random.nextInt(i + 1)
                        val tmp = list[i]
                        list[i] = list[j]
                        list[j] = tmp
                }
        }

        private fun pushHistoryLocked(path: String) {
                if (shuffleHistory.size >= MAX_HISTORY) {
                        shuffleHistory.removeFirst()
                }
                shuffleHistory.addLast(path)
        }

        companion object {
                private const val MAX_HISTORY = 128
        }
}
