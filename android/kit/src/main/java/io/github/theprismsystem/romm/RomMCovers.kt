// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm

import android.util.Log
import io.github.theprismsystem.romm.sync.RomMApiClient
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.async
import kotlinx.coroutines.awaitAll
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext
import kotlinx.serialization.builtins.MapSerializer
import kotlinx.serialization.builtins.serializer
import kotlinx.serialization.json.Json
import java.io.File

/**
 * RomM's cover art for the game grid. After RomM connects, every cover is downloaded in the
 * background; a cover the grid shows before its download is fetched right then.
 */
object RomMCovers {
    private const val TAG = "RomM"
    private const val DOWNLOADS_AT_ONCE = 6
    private val json = Json { ignoreUnknownKeys = true }
    private val indexSerializer = MapSerializer(Long.serializer(), String.serializer())
    private val refreshLock = Mutex()

    /** Cover path on the server by ROM id, for ROMs that have a cover. */
    @Volatile private var covers: Map<Long, String>? = null

    private fun directory() = File(RomMManager.rommDirectory(), "covers").apply { mkdirs() }

    private fun indexFile() = File(RomMManager.rommDirectory(), "covers.json")

    private fun index(): Map<Long, String> = covers ?: synchronized(this) {
        covers ?: runCatching { json.decodeFromString(indexSerializer, indexFile().readText()) }
            .getOrDefault(emptyMap()).also { covers = it }
    }

    fun hasIndex(): Boolean = indexFile().exists()

    /**
     * Lists RomM's covers again when [relist] is set or none were listed yet, then downloads every
     * cover that isn't on the device. Blocking; run off the main thread.
     */
    suspend fun refresh(credentials: RomMCredentials, platformIds: List<Long>, relist: Boolean) =
        refreshLock.withLock { refreshLocked(credentials, platformIds, relist) }

    private suspend fun refreshLocked(credentials: RomMCredentials, platformIds: List<Long>, relist: Boolean) {
        if (!RomMManager.host.downloadsAllCovers) return
        val api = RomMApiClient(credentials)
        val listed = if (RomMCoverPaths.shouldList(platformIds, relist, hasIndex())) {
            runCatching { api.listCovers(platformIds) }
                .onFailure { Log.w(TAG, "Listing covers failed: ${it.message}") }
                .getOrNull()
        } else {
            null
        }
        if (listed != null) {
            val hadCovers = index().isNotEmpty()
            covers = listed
            runCatching { indexFile().writeAtomically(json.encodeToString(indexSerializer, listed).toByteArray()) }
            RomMCoverPaths.stale(directory().list()?.toSet() ?: emptySet(), listed)
                .forEach { File(directory(), it).delete() }
            if (!hadCovers && listed.isNotEmpty()) withContext(Dispatchers.Main) { RomMManager.host.onCoversChanged() }
        }
        downloadMissing(api)
    }

    private suspend fun downloadMissing(api: RomMApiClient) = coroutineScope {
        val missing = index().filter { (romId, path) -> !file(romId, path).exists() }.entries.toList()
        if (missing.isEmpty()) return@coroutineScope
        Log.i(TAG, "Downloading ${missing.size} covers")
        missing.chunked((missing.size + DOWNLOADS_AT_ONCE - 1) / DOWNLOADS_AT_ONCE).map { part ->
            async(Dispatchers.IO) { part.forEach { (romId, path) -> download(api, romId, path) } }
        }.awaitAll()
    }

    private fun file(romId: Long, path: String) = File(directory(), RomMCoverPaths.fileName(romId, path))

    private fun download(api: RomMApiClient, romId: Long, path: String): File? = runCatching {
        val target = file(romId, path)
        val partial = RomMCoverPaths.partialFile(directory(), romId)
        partial.writeBytes(api.downloadCover(path))
        if (!partial.renameTo(target)) partial.delete()
        target.takeIf { it.exists() }
    }.onFailure { Log.w(TAG, "Cover for ROM $romId failed: ${it.message}") }.getOrNull()

    /** RomM's cover for a ROM straight from the server, not kept here; null if there is none. Blocking. */
    fun fetch(romId: Long): ByteArray? {
        val api = RomMApiClient(RomMManager.prefs.credentials ?: return null)
        return runCatching { api.coverPath(romId)?.let(api::downloadCover) }
            .onFailure { Log.w(TAG, "Cover for ROM $romId failed: ${it.message}") }.getOrNull()
    }

    /** Part of the grid's cover cache key, so a game shows RomM's cover once RomM has one. */
    fun coverKey(romId: Long?): String = romId?.let { index()[it] } ?: ""

    /** RomM's cover for a ROM, downloading it first if needed; null if RomM has none. Blocking. */
    fun coverFile(romId: Long?): File? {
        if (romId == null) return null
        val path = index()[romId] ?: return null
        val file = file(romId, path)
        if (file.exists()) return file
        val credentials = RomMManager.prefs.credentials ?: return null
        return download(RomMApiClient(credentials), romId, path)
    }
}
