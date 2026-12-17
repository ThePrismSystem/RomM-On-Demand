package io.github.theprismsystem.romm

import org.junit.Assert.assertTrue
import org.junit.Test

class KitSmokeTest {
    @Test
    fun kitVersionIsSet() {
        assertTrue(RomMKit.VERSION.isNotEmpty())
    }
}
