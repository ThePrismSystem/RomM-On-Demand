// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm

import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.buildJsonObject
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.put

/** The RAM and storage cache sizes the player can pick, and the engine settings they become. */
object CacheSettings {
    val RAM_CHOICES_GB = listOf(1, 2, 4, 6, 8)
    val STORAGE_CHOICES_GB = listOf(1, 4, 8, 12, 16, 20)
    const val DEFAULT_RAM_GB = 2
    const val DEFAULT_STORAGE_GB = 4
    const val MIN_STORAGE_GB = 1
    const val MAX_STORAGE_GB = 20
    private const val MIB_PER_GB = 1024
    private const val MEMORY_RESERVE_SHARE = 5
    private const val MAX_MEMORY_RESERVE_MIB = 1536

    /** A custom storage size typed by the player: a whole number of GB from 1 to 20, else null. */
    fun parseStorageGb(text: String): Int? =
        text.trim().toIntOrNull()?.takeIf { it in MIN_STORAGE_GB..MAX_STORAGE_GB }

    /** The largest RAM choice that fits in an older cache size given in MiB. */
    fun ramGbFromMib(mib: Int): Int =
        RAM_CHOICES_GB.lastOrNull { it * MIB_PER_GB <= mib } ?: RAM_CHOICES_GB.first()

    /**
     * The storage cache folder: on the chosen drive, else the first one. A chosen drive that isn't
     * mounted stays chosen, so its cache is used again once it's back.
     */
    fun storageDir(chosen: String?, available: List<String>): String? =
        (chosen ?: available.firstOrNull())?.let { "$it/romm-cache" }

    /**
     * The memory the RAM cache leaves alone, a fifth of the device's, but at most 1.5 GB. The cache
     * shrinks when less than that is available; Android ends other apps, such as a VPN, when memory
     * runs out. Large games leave less than 3 GB of 15 even without a cache.
     */
    fun memoryReserveMib(deviceBytes: Long): Int =
        (deviceBytes / MEMORY_RESERVE_SHARE shr 20).toInt().coerceAtMost(MAX_MEMORY_RESERVE_MIB)

    /**
     * The host's engine tuning with both caches set. Without a storage folder the storage cache is
     * off (an empty path).
     */
    fun engineJson(ramGb: Int, storageGb: Int, storageDir: String?, tuning: String, memoryReserveMib: Int): String {
        val base = Json.parseToJsonElement(tuning).jsonObject
        val cache = base["cache"]?.jsonObject ?: JsonObject(emptyMap())
        val disk = buildJsonObject {
            put("path", storageDir ?: "")
            put("max_size_mib", storageGb * MIB_PER_GB)
        }
        val sized = cache + mapOf(
            "max_size_mib" to JsonPrimitive(ramGb * MIB_PER_GB),
            "memory_reserve_mib" to JsonPrimitive(memoryReserveMib),
            "disk" to disk,
        )
        return JsonObject(base + ("cache" to JsonObject(sized))).toString()
    }
}
