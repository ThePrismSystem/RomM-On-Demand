// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm

import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.launch

/** What [RomMNative.launchProgress] returns. */
data class LaunchSample(val loading: Boolean, val waitedMs: Long, val loadedBytes: Long, val bytesPerSecond: Long) {
    companion object {
        fun of(values: LongArray) = LaunchSample(values[0] != 0L, values[1], values[2], values[3])
    }
}

/** A streamed game that is loading. [expectedBytes] is what it read the last time, if it's known. */
data class LaunchProgress(
    val loadedBytes: Long,
    val expectedBytes: Long?,
    val bytesPerSecond: Long,
    val waitedMs: Long,
) {
    /** Games that load from RAM or a fast storage cache never get here. */
    val visible: Boolean get() = waitedMs >= SHOW_AFTER_MS

    /** Null when there is nothing to compare with, or when the game reads more than the last time. */
    val fraction: Float?
        get() = expectedBytes?.takeIf { it > 0 && loadedBytes <= it }?.let { loadedBytes.toFloat() / it }

    private companion object {
        const val SHOW_AFTER_MS = 1_000L
    }
}

/** Follows a streamed game from its start until it has loaded, and remembers how much it read. */
class LaunchWatcher(
    private val scope: CoroutineScope,
    private val pollMs: Long,
    private val sample: () -> LaunchSample?,
    private val lastSize: (Long) -> Long?,
    private val saveSize: (Long, Long) -> Unit,
) {
    private val _progress = MutableStateFlow<LaunchProgress?>(null)
    val progress: StateFlow<LaunchProgress?> = _progress

    private var watching: Job? = null
    private var watchedPath: String? = null

    @Synchronized
    fun begin(path: String, fileId: Long) {
        watching?.cancel()
        _progress.value = null
        watchedPath = path
        watching = scope.launch {
            val expected = lastSize(fileId)
            var now = sample()
            while (now != null && now.loading) {
                show(path, LaunchProgress(now.loadedBytes, expected, now.bytesPerSecond, now.waitedMs))
                delay(pollMs)
                now = sample()
            }
            if (now != null) finish(path, fileId, now.loadedBytes)
        }
    }

    /** The game has stopped. One that was still loading says nothing about its size. */
    @Synchronized
    fun end(path: String) {
        if (watchedPath != path) return
        watchedPath = null
        watching?.cancel()
        _progress.value = null
    }

    @Synchronized
    private fun show(path: String, progress: LaunchProgress) {
        if (watchedPath == path) _progress.value = progress
    }

    @Synchronized
    private fun finish(path: String, fileId: Long, loadedBytes: Long) {
        if (watchedPath != path) return
        _progress.value = null
        saveSize(fileId, loadedBytes)
    }
}
