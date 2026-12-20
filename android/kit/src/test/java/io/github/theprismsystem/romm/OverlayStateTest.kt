// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm

import org.junit.Assert.assertEquals
import org.junit.Test

class OverlayStateTest {
    private fun assertCrosses(state: OverlayState) = assertEquals(state, OverlayState.of(state.numbers(), state.stats))

    @Test
    fun aLoadingGameCrossesBetweenProcesses() {
        assertCrosses(OverlayState(LaunchProgress(5, 10, 3, 1_200), StreamWait.NONE, "12 MB/s"))
        assertCrosses(OverlayState(LaunchProgress(5, null, 0, 0), StreamWait.UNREACHABLE, null))
    }

    @Test
    fun aGameThatHasLoadedCrossesBetweenProcesses() {
        assertCrosses(OverlayState(null, StreamWait.SLOW, null))
    }
}
