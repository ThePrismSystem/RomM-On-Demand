package io.github.theprismsystem.romm

import org.junit.Assert.assertEquals
import org.junit.Test
import java.io.File

class StorageLocationsTest {
    @Test
    fun locationListDropsUnmountedVolumes() {
        val internal = File("/storage/emulated/0/Android/data/app/files")
        val sd = File("/storage/6B10-F074/Android/data/app/files")
        val gone = File("/storage/0000-0000/Android/data/app/files")
        val usable = StorageLocations.usable(listOf(internal, null, sd, gone)) { it != gone }
        assertEquals(listOf(internal, sd), usable)
    }
}
