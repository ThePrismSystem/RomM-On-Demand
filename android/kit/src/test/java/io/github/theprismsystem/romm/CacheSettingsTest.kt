package io.github.theprismsystem.romm

import kotlinx.serialization.json.Json
import kotlinx.serialization.json.double
import kotlinx.serialization.json.int
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class CacheSettingsTest {
    @Test
    fun offersTheAgreedChoices() {
        assertEquals(listOf(1, 2, 4, 6, 8), CacheSettings.RAM_CHOICES_GB)
        assertEquals(listOf(1, 4, 8, 12, 16, 20), CacheSettings.STORAGE_CHOICES_GB)
        assertEquals(2, CacheSettings.DEFAULT_RAM_GB)
        assertEquals(4, CacheSettings.DEFAULT_STORAGE_GB)
    }

    @Test
    fun customStorageSizeIsBoundedOneToTwenty() {
        assertEquals(1, CacheSettings.parseStorageGb("1"))
        assertEquals(20, CacheSettings.parseStorageGb("20"))
        assertEquals(7, CacheSettings.parseStorageGb(" 7 "))
        for (bad in listOf("0", "21", "abc", "", "4.5", "-3", "999999999999")) {
            assertNull(bad, CacheSettings.parseStorageGb(bad))
        }
    }

    @Test
    fun engineJsonCarriesBothCaches() {
        val tuning = """{"cache":{"block_size_mib":0.25,"foreground_slots":8}}"""
        val json = Json.parseToJsonElement(CacheSettings.engineJson(6, 12, "/x/romm-cache", tuning, 3051))
        val cache = json.jsonObject.getValue("cache").jsonObject
        assertEquals(6144, cache.getValue("max_size_mib").jsonPrimitive.int)
        assertEquals(3051, cache.getValue("memory_reserve_mib").jsonPrimitive.int)
        assertEquals(0.25, cache.getValue("block_size_mib").jsonPrimitive.double, 0.0)
        assertEquals(8, cache.getValue("foreground_slots").jsonPrimitive.int)
        val disk = cache.getValue("disk").jsonObject
        assertEquals("/x/romm-cache", disk.getValue("path").jsonPrimitive.content)
        assertEquals(12288, disk.getValue("max_size_mib").jsonPrimitive.int)
    }

    @Test
    fun leavesAFifthOfTheMemoryToOtherAppsButAtMostOneAndAHalfGb() {
        assertEquals(819, CacheSettings.memoryReserveMib(4L shl 30))
        assertEquals(1228, CacheSettings.memoryReserveMib(6L shl 30))
        assertEquals(1536, CacheSettings.memoryReserveMib(8L shl 30))
        assertEquals(1536, CacheSettings.memoryReserveMib(15_621_188L * 1024))
    }

    @Test
    fun engineJsonWithoutAStorageDirTurnsStorageOff() {
        val json = Json.parseToJsonElement(CacheSettings.engineJson(2, 4, null, "{}", 0))
        val disk = json.jsonObject.getValue("cache").jsonObject.getValue("disk").jsonObject
        assertEquals("", disk.getValue("path").jsonPrimitive.content)
    }

    @Test
    fun managerSendsBothCachesToTheEngine() {
        val sd = "/storage/6B10-F074/Android/data/app/files"
        val internal = "/storage/emulated/0/Android/data/app/files"
        assertEquals("$sd/romm-cache", CacheSettings.storageDir(sd, listOf(internal, sd)))
        assertEquals("$internal/romm-cache", CacheSettings.storageDir(null, listOf(internal, sd)))
        // A chosen drive that isn't mounted right now stays chosen; the engine runs from RAM until it's back.
        assertEquals("$sd/romm-cache", CacheSettings.storageDir(sd, listOf(internal)))
        assertNull(CacheSettings.storageDir(null, emptyList()))
    }

    @Test
    fun anOldCacheSizeBecomesTheNearestChoiceBelowIt() {
        assertEquals(2, CacheSettings.ramGbFromMib(2048))
        assertEquals(2, CacheSettings.ramGbFromMib(3000))
        assertEquals(6, CacheSettings.ramGbFromMib(6144))
        assertEquals(8, CacheSettings.ramGbFromMib(16384))
        assertEquals(1, CacheSettings.ramGbFromMib(512))
    }
}
