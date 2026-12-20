// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm.sync

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class GameProcessesTest {
    private val processes = GameProcesses<Int>()

    @Test
    fun aGameEndsWithItsProcess() {
        processes.began(1, "romm://33/a.iso")
        assertEquals("romm://33/a.iso", processes.ended(1))
        assertNull("only once", processes.ended(1))
    }

    @Test
    fun aRestartIsNotTheEndOfTheGame() {
        processes.began(1, "romm://33/a.iso")
        processes.restarting(1)
        assertNull(processes.ended(1))
        processes.began(2, "romm://33/a.iso")
        assertEquals("romm://33/a.iso", processes.ended(2))
    }

    @Test
    fun theNextGameMayBeginBeforeTheLastProcessIsGone() {
        processes.began(1, "romm://33/a.iso")
        processes.began(2, "romm://34/b.iso")
        assertEquals("romm://33/a.iso", processes.ended(1))
        assertEquals("romm://34/b.iso", processes.ended(2))
    }
}
