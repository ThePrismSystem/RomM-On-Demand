package io.github.theprismsystem.romm.sync

import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.async
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeoutOrNull
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class BootGateTest {
    @Test
    fun bootGateTimesOut() = runBlocking {
        val gate = BootGate()
        val release = CompletableDeferred<Unit>()
        var written = false
        val download = async {
            release.await()
            gate.write { written = true }
        }

        // The game boots once the pull has had its time; a download that finishes later must not
        // touch files the game is using.
        assertNull(withTimeoutOrNull(10) { download.await() })
        gate.close()
        release.complete(Unit)

        assertFalse(download.await())
        assertFalse(written)
    }

    @Test
    fun writesBeforeBootGoThrough() {
        val gate = BootGate()
        var count = 0
        assertTrue(gate.write { count++ })
        assertEquals(1, count)
    }

    @Test
    fun startingAGameClosesTheGatesOfItsMenuPicks() {
        val gates = MenuGates()
        val picked = gates.open("game")
        val other = gates.open("other")
        gates.close("game")

        assertFalse(picked.write {})
        assertTrue(other.write {})
        // The next pick, after the game was played, gets a gate of its own.
        assertTrue(gates.open("game").write {})
    }
}
