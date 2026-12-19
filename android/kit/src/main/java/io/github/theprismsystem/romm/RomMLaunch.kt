// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm

import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.launch

/** Whether a game has been waiting for its data for some seconds. In the order of RomM::Wait::State. */
enum class StreamWait { NONE, SLOW, UNREACHABLE }

/** What [RomMNative.launchProgress] returns. */
data class LaunchSample(
    val loading: Boolean,
    val waitedMs: Long,
    val loadedBytes: Long,
    val bytesPerSecond: Long,
    val wait: StreamWait = StreamWait.NONE,
) {
    companion object {
        fun of(values: LongArray) =
            LaunchSample(values[0] != 0L, values[1], values[2], values[3], StreamWait.entries[values[4].toInt()])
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

    /** Whether data comes in at a speed worth showing. */
    val arriving: Boolean get() = bytesPerSecond >= SLOWEST_SHOWN

    /** Null when there is nothing to compare with, or when the game reads more than the last time. */
    val fraction: Float?
        get() = expectedBytes?.takeIf { it > 0 && loadedBytes <= it }?.let { loadedBytes.toFloat() / it }

    private companion object {
        const val SHOW_AFTER_MS = 1_000L
        const val SLOWEST_SHOWN = (1L shl 20) / 10
    }
}

/**
 * Follows a streamed game. Until it has loaded, that is [progress], and the amount it read is
 * remembered for the next time. [wait] goes on until the game stops. A slow read counts while the
 * game loads only if nothing arrives, because [progress] already explains the others.
 */
class LaunchWatcher(
    private val scope: CoroutineScope,
    private val pollMs: Long,
    private val sample: () -> LaunchSample?,
    private val lastSize: (Long) -> Long?,
    private val saveSize: (Long, Long) -> Unit,
) {
    private val _progress = MutableStateFlow<LaunchProgress?>(null)
    val progress: StateFlow<LaunchProgress?> = _progress
    private val _wait = MutableStateFlow(StreamWait.NONE)
    val wait: StateFlow<StreamWait> = _wait

    private var watching: Job? = null
    private var watchedPath: String? = null

    @Synchronized
    fun begin(path: String, fileId: Long) {
        watching?.cancel()
        _progress.value = null
        _wait.value = StreamWait.NONE
        watchedPath = path
        watching = scope.launch {
            val expected = lastSize(fileId)
            var loading = true
            while (true) {
                val now = sample() ?: break
                if (now.loading) {
                    val progress = LaunchProgress(now.loadedBytes, expected, now.bytesPerSecond, now.waitedMs)
                    val explained = now.wait == StreamWait.SLOW && progress.arriving
                    show(path, progress, if (explained) StreamWait.NONE else now.wait)
                } else {
                    if (loading) finish(path, fileId, now.loadedBytes)
                    loading = false
                    show(path, null, now.wait)
                }
                delay(pollMs)
            }
        }
    }

    /** The game has stopped. One that was still loading says nothing about its size. */
    @Synchronized
    fun end(path: String) {
        if (watchedPath != path) return
        watchedPath = null
        watching?.cancel()
        _progress.value = null
        _wait.value = StreamWait.NONE
    }

    @Synchronized
    private fun show(path: String, progress: LaunchProgress?, wait: StreamWait) {
        if (watchedPath != path) return
        _progress.value = progress
        _wait.value = wait
    }

    @Synchronized
    private fun finish(path: String, fileId: Long, loadedBytes: Long) {
        if (watchedPath == path) saveSize(fileId, loadedBytes)
    }
}
