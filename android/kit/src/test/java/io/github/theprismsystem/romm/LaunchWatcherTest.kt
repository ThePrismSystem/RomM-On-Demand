// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm

import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.test.TestScope
import kotlinx.coroutines.test.advanceTimeBy
import kotlinx.coroutines.test.runCurrent
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

@OptIn(ExperimentalCoroutinesApi::class)
class LaunchWatcherTest {
    private var native: LaunchSample? = null
    private val sizes = HashMap<Long, Long>()
    private fun TestScope.newWatcher() =
        LaunchWatcher(backgroundScope, POLL_MS, { native }, { sizes[it] }, { id, bytes -> sizes[id] = bytes })

    @Test
    fun followsTheLaunchUntilItIsOver() = runTest {
        val watcher = newWatcher()
        native = LaunchSample(loading = true, waitedMs = 1500, loadedBytes = 5 * MB, bytesPerSecond = 2 * MB)
        watcher.begin("romm://7/a", 7)
        runCurrent()
        assertEquals(LaunchProgress(5 * MB, null, 2 * MB, 1500), watcher.progress.value)
        native = LaunchSample(loading = true, waitedMs = 2500, loadedBytes = 9 * MB, bytesPerSecond = 0)
        advanceTimeBy(POLL_MS + 1)
        assertEquals(LaunchProgress(9 * MB, null, 0, 2500), watcher.progress.value)
        native = LaunchSample(loading = false, waitedMs = 2500, loadedBytes = 10 * MB, bytesPerSecond = 0)
        advanceTimeBy(POLL_MS + 1)
        assertNull(watcher.progress.value)
        assertEquals(mapOf(7L to 10 * MB), sizes)
    }

    @Test
    fun aSlowReadIsOnlyReportedWhileLoadingWhenNothingArrives() = runTest {
        val watcher = newWatcher()
        native = LaunchSample(true, waitedMs = 4000, loadedBytes = 5 * MB, bytesPerSecond = 2 * MB, StreamWait.SLOW)
        watcher.begin("romm://7/a", 7)
        runCurrent()
        assertEquals(StreamWait.NONE, watcher.wait.value)
        native = native?.copy(bytesPerSecond = 0)
        advanceTimeBy(POLL_MS + 1)
        assertEquals(StreamWait.SLOW, watcher.wait.value)
        native = native?.copy(loading = false, bytesPerSecond = 2 * MB)
        advanceTimeBy(POLL_MS + 1)
        assertEquals(StreamWait.SLOW, watcher.wait.value)
    }

    @Test
    fun aLostConnectionIsReportedWhateverStillArrives() = runTest {
        val watcher = newWatcher()
        native = LaunchSample(true, waitedMs = 4000, loadedBytes = 5 * MB, bytesPerSecond = 2 * MB, StreamWait.UNREACHABLE)
        watcher.begin("romm://7/a", 7)
        runCurrent()
        assertEquals(StreamWait.UNREACHABLE, watcher.wait.value)
    }

    @Test
    fun comparesWithTheLaunchBefore() = runTest {
        sizes[7] = 20 * MB
        val watcher = newWatcher()
        native = LaunchSample(loading = true, waitedMs = 0, loadedBytes = 5 * MB, bytesPerSecond = 0)
        watcher.begin("romm://7/a", 7)
        runCurrent()
        assertEquals(20 * MB, watcher.progress.value?.expectedBytes)
    }

    @Test
    fun aGameThatStopsWhileLoadingLeavesTheSizeAlone() = runTest {
        sizes[7] = 20 * MB
        val watcher = newWatcher()
        native = LaunchSample(loading = true, waitedMs = 1500, loadedBytes = 5 * MB, bytesPerSecond = 0)
        watcher.begin("romm://7/a", 7)
        runCurrent()
        watcher.end("romm://7/a")
        assertNull(watcher.progress.value)
        native = LaunchSample(loading = false, waitedMs = 1500, loadedBytes = 5 * MB, bytesPerSecond = 0)
        advanceTimeBy(10 * POLL_MS)
        assertNull(watcher.progress.value)
        assertEquals(mapOf(7L to 20 * MB), sizes)
    }

    @Test
    fun theEndOfAnotherGameChangesNothing() = runTest {
        val watcher = newWatcher()
        native = LaunchSample(loading = true, waitedMs = 1500, loadedBytes = 5 * MB, bytesPerSecond = 0)
        watcher.begin("romm://7/a", 7)
        runCurrent()
        watcher.end("/storage/other.nsp")
        assertEquals(5 * MB, watcher.progress.value?.loadedBytes)
    }

    @Test
    fun aNewLaunchReplacesTheLastOne() = runTest {
        val watcher = newWatcher()
        native = LaunchSample(loading = true, waitedMs = 1500, loadedBytes = 5 * MB, bytesPerSecond = 0)
        watcher.begin("romm://7/a", 7)
        runCurrent()
        watcher.begin("romm://8/b", 8)
        native = LaunchSample(loading = false, waitedMs = 1500, loadedBytes = 6 * MB, bytesPerSecond = 0)
        advanceTimeBy(10 * POLL_MS)
        assertEquals(mapOf(8L to 6 * MB), sizes)
    }

    @Test
    fun withoutAnEngineThereIsNoProgress() = runTest {
        val watcher = newWatcher()
        watcher.begin("romm://7/a", 7)
        advanceTimeBy(10 * POLL_MS)
        assertNull(watcher.progress.value)
        assertTrue(sizes.isEmpty())
    }

    @Test
    fun tellsWhenTheGameWaitsForItsData() = runTest {
        val watcher = newWatcher()
        val playing = LaunchSample(loading = false, waitedMs = 0, loadedBytes = MB, bytesPerSecond = 0)
        native = playing
        watcher.begin("romm://7/a", 7)
        runCurrent()
        assertEquals(StreamWait.NONE, watcher.wait.value)
        native = playing.copy(wait = StreamWait.UNREACHABLE)
        advanceTimeBy(POLL_MS + 1)
        assertEquals(StreamWait.UNREACHABLE, watcher.wait.value)
        native = playing
        advanceTimeBy(POLL_MS + 1)
        assertEquals(StreamWait.NONE, watcher.wait.value)
    }

    @Test
    fun noGameWaitsAfterItsEnd() = runTest {
        val watcher = newWatcher()
        native = LaunchSample(false, 0, MB, 0, StreamWait.SLOW)
        watcher.begin("romm://7/a", 7)
        runCurrent()
        assertEquals(StreamWait.SLOW, watcher.wait.value)
        watcher.end("romm://7/a")
        advanceTimeBy(10 * POLL_MS)
        assertEquals(StreamWait.NONE, watcher.wait.value)
    }

    @Test
    fun theSizeIsSavedOnce() = runTest {
        val watcher = newWatcher()
        native = LaunchSample(loading = false, waitedMs = 0, loadedBytes = 5 * MB, bytesPerSecond = 0)
        watcher.begin("romm://7/a", 7)
        runCurrent()
        sizes.clear()
        advanceTimeBy(10 * POLL_MS)
        assertTrue(sizes.isEmpty())
    }

    @Test
    fun readsTheNativeValues() {
        assertEquals(LaunchSample(true, 2, 3, 4, StreamWait.SLOW), LaunchSample.of(longArrayOf(1, 2, 3, 4, 1)))
        assertEquals(StreamWait.UNREACHABLE, LaunchSample.of(longArrayOf(0, 0, 0, 0, 2)).wait)
    }

    @Test
    fun showsOnlyAfterRealWaiting() {
        assertFalse(LaunchProgress(MB, null, 0, waitedMs = 999).visible)
        assertTrue(LaunchProgress(MB, null, 0, waitedMs = 1000).visible)
    }

    @Test
    fun theShareIsUnknownOnceThereIsMoreThanLastTime() {
        assertNull(LaunchProgress(5 * MB, null, 0, 0).fraction)
        assertEquals(.25f, LaunchProgress(5 * MB, 20 * MB, 0, 0).fraction)
        assertEquals(1f, LaunchProgress(20 * MB, 20 * MB, 0, 0).fraction)
        assertNull(LaunchProgress(21 * MB, 20 * MB, 0, 0).fraction)
    }

    private companion object {
        const val MB = 1L shl 20
        const val POLL_MS = 500L
    }
}
