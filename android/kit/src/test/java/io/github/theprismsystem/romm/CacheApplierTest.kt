package io.github.theprismsystem.romm

import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.test.advanceTimeBy
import kotlinx.coroutines.test.runCurrent
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Test

@OptIn(ExperimentalCoroutinesApi::class)
class CacheApplierTest {
    @Test
    fun appliesOnceTheChangesStop() = runTest {
        var applied = 0
        val applier = CacheApplier(backgroundScope, settleMs = 1_000, retryMs = 5_000) { applied++; true }
        applier.changed()
        advanceTimeBy(600)
        applier.changed()
        advanceTimeBy(600)
        applier.changed()
        advanceTimeBy(999)
        runCurrent()
        assertEquals(0, applied)
        advanceTimeBy(2)
        runCurrent()
        assertEquals(1, applied)
    }

    @Test
    fun retriesWhileTheEngineIsBusy() = runTest {
        val busy = ArrayDeque(listOf(true, true, false))
        var tries = 0
        val applier = CacheApplier(backgroundScope, settleMs = 1_000, retryMs = 5_000) {
            tries++
            !busy.removeFirst()
        }
        applier.changed()
        advanceTimeBy(1_000L + 2 * 5_000)
        assertEquals(2, tries)
        runCurrent()
        assertEquals(3, tries)
        advanceTimeBy(60_000)
        assertEquals(3, tries)
    }
}
