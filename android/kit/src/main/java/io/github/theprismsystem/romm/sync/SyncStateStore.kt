// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm.sync

import io.github.theprismsystem.romm.writeAtomically
import kotlinx.serialization.Serializable
import kotlinx.serialization.json.Json
import java.io.File
import java.io.IOException

@Serializable
internal data class SyncStateFile(
    val synced: Map<String, String> = emptyMap(),
    val pending: List<SaveTarget> = emptyList(),
    /** RomM versions the player turned down in the save picker, by the same keys as [synced]. */
    val declined: Map<String, String> = emptyMap(),
)

/**
 * What save sync remembers between sessions. A state that can't be saved, on a full device for
 * example, is only reported: at worst a save uploads again or the player is asked once more.
 */
internal class SyncStateStore(private val file: () -> File, private val warn: (String) -> Unit) {
    private val json = Json { ignoreUnknownKeys = true }

    @Synchronized
    fun read(): SyncStateFile =
        runCatching { json.decodeFromString(SyncStateFile.serializer(), file().readText()) }.getOrDefault(SyncStateFile())

    @Synchronized
    fun update(change: (SyncStateFile) -> SyncStateFile) {
        val updated = change(read())
        try {
            file().writeAtomically(json.encodeToString(SyncStateFile.serializer(), updated).toByteArray())
        } catch (e: IOException) {
            warn("Saving the sync state failed: ${e.message}")
        }
    }

    fun synced(key: String): String? = read().synced.forKey(key)

    fun declined(key: String): String? = read().declined.forKey(key)

    /** Saves used to be recorded per ROM, whichever version of the game they were for. */
    private fun Map<String, String>.forKey(key: String): String? =
        this[key] ?: if (key.contains(SAVES)) this[key.substringBefore(SAVES) + SAVES] else null

    companion object {
        private const val SAVES = "|saves"

        fun savesKey(target: SaveTarget) = "${target.romId}$SAVES|${target.key}"

        fun stateKey(target: SaveTarget, slot: Int) = "${target.romId}|state|${target.key}|$slot"
    }
}
