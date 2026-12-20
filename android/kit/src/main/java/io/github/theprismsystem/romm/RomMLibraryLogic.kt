// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm

import kotlinx.serialization.SerialName
import kotlinx.serialization.Serializable
import kotlinx.serialization.builtins.ListSerializer
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.contentOrNull
import kotlinx.serialization.json.int
import kotlinx.serialization.json.jsonArray
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive
import kotlinx.serialization.json.long
import java.io.File
import java.net.URLDecoder

/** Paths of the form `romm://<file id>/<file name>`, which the native RomM glue streams. */
object RomMPaths {
    const val PREFIX = "romm://"

    fun isRomMPath(path: String): Boolean = path.startsWith(PREFIX)

    fun build(fileId: Long, fileName: String): String =
        "$PREFIX$fileId/${fileName.replace('/', '_')}"

    fun fileId(path: String): Long? {
        if (!isRomMPath(path)) return null
        val digits = path.substring(PREFIX.length).substringBefore('/')
        if (digits.isEmpty() || !digits.all { it in '0'..'9' }) return null
        return digits.toLongOrNull()
    }

    /** Whether a file name ends in one of [extensions] (lower case, without the dot). */
    fun hasExtension(name: String, extensions: Set<String>): Boolean =
        name.substringAfterLast('.', "").lowercase() in extensions
}

/** One file of the RomM-On-Demand catalog, as `romm_engine_list_files` describes it. */
@Serializable
data class RomMFile(
    @SerialName("file_id") val fileId: Long,
    @SerialName("rom_id") val romId: Long,
    val filename: String,
    @SerialName("size_bytes") val sizeBytes: Long,
    @SerialName("platform_slug") val platformSlug: String? = null,
    /** RomM's category for a file in a game folder's subfolder, such as "update" or "dlc". */
    val category: String? = null,
    /** The name RomM shows for the file's game. */
    @SerialName("rom_name") val romName: String? = null,
) {
    val path: String get() = RomMPaths.build(fileId, filename)
}

object RomMCatalog {
    private val json = Json { ignoreUnknownKeys = true }
    private val serializer = ListSerializer(RomMFile.serializer())

    fun parse(text: String): List<RomMFile> = json.decodeFromString(serializer, text)

    fun encode(files: List<RomMFile>): String = json.encodeToString(serializer, files)

    /** The files a host can open, by file name. */
    fun playable(files: List<RomMFile>, isSupported: (String) -> Boolean): List<RomMFile> =
        files.filter { isSupported(it.filename) }

    /** RomM's categories for files that only add to a game, rather than being one. */
    val ADD_ON_CATEGORIES = setOf("update", "dlc")

    /**
     * The files that are games of their own: supported, and not in an update or DLC folder. Hacks,
     * demos, translations and prototypes are versions of the game, so they stay.
     */
    fun games(files: List<RomMFile>, isSupported: (String) -> Boolean): List<RomMFile> =
        playable(files.filter { it.category !in ADD_ON_CATEGORIES }, isSupported)
}

/** Which RomM file and ROM a game was matched to. */
@Serializable
data class RomMGameLink(val romId: Long, val fileId: Long, val fileName: String = "")

/**
 * Compares a host's games with RomM's. A game's key identifies the exact game (for example its
 * game ID, revision and disc, or its title ID); games without a key are never matched.
 */
object RomMGameList {
    /**
     * Drops the RomM entry of each local game, so the local one is shown. A hack can have the same
     * key as its original, so of several ROMs only the one with the most similar name goes.
     */
    fun <T, K : Any> hideRemoteDuplicates(
        games: List<T>,
        romIdOfFile: Map<Long, Long>,
        path: (T) -> String,
        key: (T) -> K?,
    ): List<T> {
        val (remote, local) = games.partition { RomMPaths.isRomMPath(path(it)) }
        val remoteByKey = remote.groupBy(key)
        fun romOf(game: T) = RomMPaths.fileId(path(game))?.let { romIdOfFile[it] }
        val hidden = local.flatMap { game ->
            val sharing = key(game)?.let { remoteByKey[it] }.orEmpty()
            val match = mostSimilar(path(game), sharing, path)
            sharing.filter { it == match || (match != null && romOf(it) != null && romOf(it) == romOf(match)) }.map(path)
        }.toSet()
        return games.filter { path(it) !in hidden }
    }

    /** Of [remote] games, the one whose file name shares the most words with the one at [localPath]. */
    fun <T> mostSimilar(localPath: String, remote: List<T>, path: (T) -> String): T? {
        val wanted = words(localPath)
        return remote.maxWithOrNull(
            compareBy<T> { game ->
                val words = words(path(game))
                wanted.intersect(words).size.toDouble() / wanted.union(words).size
            }.thenByDescending { RomMPaths.fileId(path(it)) ?: Long.MAX_VALUE }
        )
    }

    private val WORD = Regex("[\\p{L}\\p{N}]+")

    /** The words of a path's file name; a content:// address has the name percent-encoded. */
    private fun words(path: String): Set<String> {
        val readable =
            if (path.startsWith("content://")) runCatching { URLDecoder.decode(path.replace("+", "%2B"), "UTF-8") }.getOrDefault(path)
            else path
        return WORD.findAll(readable.substringAfterLast('/').substringBeforeLast('.').lowercase()).map { it.value }.toSet()
    }

    /**
     * The RomM games that local games belong to, by the local path. Only for local games whose key
     * several ROMs share; for the others [linksByKey] is enough.
     */

    fun <T, K : Any> linksOfLocalGames(
        games: List<T>,
        romIdOfFile: Map<Long, Long>,
        path: (T) -> String,
        key: (T) -> K?,
    ): Map<String, RomMGameLink> {
        fun romOf(game: T) = RomMPaths.fileId(path(game))?.let { romIdOfFile[it] }
        val (remote, local) = games.partition { RomMPaths.isRomMPath(path(it)) }
        val remoteByKey = remote.filter { romOf(it) != null }.groupBy(key)
        return local.mapNotNull { game ->
            val sharing = key(game)?.let { remoteByKey[it] }.orEmpty()
            if (sharing.distinctBy(::romOf).size < 2) return@mapNotNull null
            val match = mostSimilar(path(game), sharing, path) ?: return@mapNotNull null
            path(game) to RomMGameLink(romOf(match)!!, RomMPaths.fileId(path(match))!!, path(match).substringAfterLast('/'))
        }.toMap()
    }

    /**
     * Maps each key found among the RomM entries to the RomM ROM its saves belong to. When several
     * RomM files share a key, the first by [preferred] wins, then the lowest file id.
     */
    fun <T, K : Any> linksByKey(
        games: List<T>,
        romIdOfFile: Map<Long, Long>,
        path: (T) -> String,
        key: (T) -> K?,
        preferred: Comparator<T>,
    ): Map<K, RomMGameLink> {
        data class Candidate<T, K>(val game: T, val key: K, val fileId: Long, val romId: Long)
        val candidates = games.mapNotNull { game ->
            val fileId = RomMPaths.fileId(path(game)) ?: return@mapNotNull null
            val romId = romIdOfFile[fileId] ?: return@mapNotNull null
            val k = key(game) ?: return@mapNotNull null
            Candidate(game, k, fileId, romId)
        }
        return candidates.groupBy { it.key }.mapValues { (_, entries) ->
            val best = entries.sortedWith(
                Comparator<Candidate<T, K>> { a, b -> preferred.compare(a.game, b.game) }
                    .thenBy { it.fileId }
            ).first()
            RomMGameLink(best.romId, best.fileId, path(best.game).substringAfterLast('/'))
        }
    }
}

object RomMServer {
    sealed interface Step {
        /** Over HTTPS, which the server offers whatever address was typed. */
        data class SignIn(val url: String) : Step
        data class AskHttp(val url: String) : Step
        data object CertificateFailure : Step
        data object Unreachable : Step
    }

    /**
     * The probe needs the address as typed: it only offers plain HTTP for an address without a
     * scheme, never for one that asked for https://.
     */
    fun probeTarget(input: String): String = input.trim().trimEnd('/')

    /** A base URL for what the user typed; a bare host becomes https://. */
    fun normalize(input: String): String {
        val trimmed = probeTarget(input)
        return if (trimmed.contains("://")) trimmed else "https://$trimmed"
    }

    fun nextStep(input: String, probeStatus: Int): Step {
        val host = normalize(input).substringAfter("://")
        return when (probeStatus) {
            RomMNative.PROTOCOL_HTTPS_AVAILABLE -> Step.SignIn("https://$host")
            RomMNative.PROTOCOL_HTTP_APPROVAL_REQUIRED -> Step.AskHttp("http://$host")
            RomMNative.PROTOCOL_CERTIFICATE_FAILURE -> Step.CertificateFailure
            else -> Step.Unreachable
        }
    }
}

/** How far the host has got reading the details of RomM games it hadn't cached. */
data class ScanProgress(val read: Int, val total: Int) {
    val fraction: Float get() = if (total == 0) 1f else read.toFloat() / total
}

/** Progress over every game being read, and for each game-grid tab (named by the host) with games being read. */
data class LibraryScan(val overall: ScanProgress, val byTab: Map<String, ScanProgress>)

/** Counts the RomM games a game-list scan has to read, as their files get opened. */
class ScanCounter(private val toRead: Map<Long, String?>) {
    private val opened = HashSet<Long>()

    val total: Int get() = toRead.size

    fun record(openedFileIds: LongArray): LibraryScan {
        openedFileIds.filterTo(opened) { it in toRead }
        val byTab = toRead.entries
            .mapNotNull { (fileId, tab) -> tab?.let { it to fileId } }
            .groupBy({ it.first }, { it.second })
            .mapValues { (_, fileIds) -> ScanProgress(fileIds.count { it in opened }, fileIds.size) }
        return LibraryScan(ScanProgress(opened.size, toRead.size), byTab)
    }

    companion object {
        /** Only games the host's game list cache doesn't hold yet are read. */
        fun forScan(catalog: List<RomMFile>, cachedPaths: Set<String>, tabsByFolder: Map<String, String>) =
            ScanCounter(
                catalog.filter { it.path !in cachedPaths }
                    .associate { it.fileId to tabsByFolder[it.platformSlug] }
            )
    }
}

/** A RomM platform: its slug, such as "ngc", and the folder its games are stored under, such as "gc". */
@Serializable
data class RemotePlatform(val slug: String, @SerialName("fs_slug") val fsSlug: String, val id: Long = 0)

object RomMPlatforms {
    /** The game-grid tab for each library folder, given the host's tab for each RomM platform slug. */
    fun tabsByFolder(platforms: List<RemotePlatform>, tabsBySlug: Map<String, String>): Map<String, String> =
        platforms.mapNotNull { platform -> tabsBySlug[platform.slug]?.let { platform.fsSlug to it } }.toMap()

    /** The ids of the platforms the host shows, for filtering RomM's ROM list. */
    fun libraryPlatformIds(platforms: List<RemotePlatform>, slugs: Set<String>): List<Long> =
        platforms.filter { it.slug in slugs }.map { it.id }
}

/** The lines of the progress list on the RomM screen: sign-in, library list, game details. */
object LibrarySteps {
    enum class State { DONE, ACTIVE, FAILED }
    enum class Kind { SIGNING_IN, SIGNED_IN, DOWNLOADING, FOUND, READING, READY, FAILED }

    data class Step(
        val state: State,
        val kind: Kind,
        val count: Int = 0,
        val total: Int = 0,
        val message: String = "",
    )

    fun of(status: RomMStatus, scan: ScanProgress?): List<Step> {
        val signedIn = Step(State.DONE, Kind.SIGNED_IN)
        return when (status) {
            RomMStatus.NotConfigured -> emptyList()
            RomMStatus.SigningIn -> listOf(Step(State.ACTIVE, Kind.SIGNING_IN))
            RomMStatus.DownloadingList -> listOf(signedIn, Step(State.ACTIVE, Kind.DOWNLOADING))
            is RomMStatus.Connected -> listOf(
                signedIn,
                Step(State.DONE, Kind.FOUND, count = status.gameCount),
                if (scan == null) Step(State.DONE, Kind.READY)
                else Step(State.ACTIVE, Kind.READING, count = scan.read, total = scan.total),
            )
            is RomMStatus.Failed -> {
                val failure = Step(State.FAILED, Kind.FAILED, message = status.message)
                if (status.signInRejected) listOf(failure) else listOf(signedIn, failure)
            }
        }
    }
}

/** The library list is downloaded again in the background once it's a day old. */
object CatalogAge {
    private const val MAX_AGE_MS = 24 * 60 * 60 * 1000L

    fun isStale(lastSyncMs: Long, nowMs: Long): Boolean =
        lastSyncMs <= 0 || nowMs < lastSyncMs || nowMs - lastSyncMs >= MAX_AGE_MS
}

/** RomM's cover images: where the server keeps them and what they're called on the device. */
object RomMCoverPaths {
    /** Whether to list RomM's covers (again). Without the platforms it would look like there are none. */
    fun shouldList(platformIds: List<Long>, relist: Boolean, hasIndex: Boolean): Boolean =
        platformIds.isNotEmpty() && (relist || !hasIndex)

    private val json = Json { ignoreUnknownKeys = true }
    private const val NOT_IN_URLS = "\"<>\\^`{|}#"

    /** The covers listed on one page of RomM's ROM list, by ROM id, and the list's size. */
    data class CoverPage(val covers: Map<Long, String>, val items: Int, val total: Int)

    /** Percent-encodes a server path as RomM gives it (with a raw space in `?ts=`) for a request. */
    fun encode(path: String): String = buildString {
        for (byte in path.toByteArray(Charsets.UTF_8)) {
            val c = byte.toInt() and 0xff
            if (c in 0x21..0x7e && c.toChar() !in NOT_IN_URLS) append(c.toChar())
            else append('%').append("%02X".format(c))
        }
    }

    /** The cover's file on the device; a new cover (its path changes with its timestamp) gets a new one. */
    fun fileName(romId: Long, coverPath: String): String = "$romId-${Integer.toHexString(coverPath.hashCode())}.img"

    /** A new file for a cover while it downloads. */
    fun partialFile(directory: File, romId: Long): File = File.createTempFile("cover-$romId-", ".part", directory)

    fun coversOnPage(page: String): CoverPage {
        val root = json.parseToJsonElement(page).jsonObject
        val items = root.getValue("items").jsonArray
        val covers = items.mapNotNull { item ->
            // The small cover is about the size of a grid card.
            coverOf(item.jsonObject, "path_cover_small")
                ?.let { item.jsonObject.getValue("id").jsonPrimitive.long to it }
        }.toMap()
        return CoverPage(covers, items.size, root.getValue("total").jsonPrimitive.int)
    }

    /** The large cover of one ROM as the API describes it, or the small one if that's all there is. */
    fun coverOfRom(rom: String): String? {
        val parsed = json.parseToJsonElement(rom).jsonObject
        return coverOf(parsed, "path_cover_large") ?: coverOf(parsed, "path_cover_small")
    }

    private fun coverOf(rom: JsonObject, key: String): String? =
        rom[key]?.jsonPrimitive?.contentOrNull?.ifEmpty { null }

    /** Downloaded cover files that no listed cover uses any more. */
    fun stale(existing: Set<String>, covers: Map<Long, String>): Set<String> =
        existing - covers.map { (romId, path) -> fileName(romId, path) }.toSet()
}

/**
 * Runs [load] once, the first time [ensure] is called while [ready]. A call before that loads
 * nothing and doesn't count, so the load runs again on a later call.
 */
class LoadWhenReady(private val ready: () -> Boolean, private val load: () -> Unit) {
    @Volatile private var loaded = false

    fun ensure() {
        if (loaded || !ready()) return
        synchronized(this) {
            if (loaded) return
            load()
            loaded = true
        }
    }
}
