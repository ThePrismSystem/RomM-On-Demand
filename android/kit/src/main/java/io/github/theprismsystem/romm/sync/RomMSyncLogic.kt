// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm.sync

import kotlinx.serialization.SerialName
import kotlinx.serialization.Serializable
import io.github.theprismsystem.romm.PARTIAL_SUFFIX
import io.github.theprismsystem.romm.hiddenSibling
import io.github.theprismsystem.romm.moveTo
import java.io.ByteArrayInputStream
import java.io.ByteArrayOutputStream
import java.io.File
import java.io.IOException
import java.security.MessageDigest
import java.time.OffsetDateTime
import java.util.zip.ZipEntry
import java.util.zip.ZipInputStream
import java.util.zip.ZipOutputStream

class ArchiveEntry(val name: String, val data: ByteArray)

/** A file on the device that belongs to a save set, named the way it travels in the archive. */
data class SaveMember(val name: String, val file: File)

/** Content hashes computed the way RomM computes `content_hash`, so the two can be compared. */
object RomMHash {
    private fun md5(bytes: ByteArray): String =
        MessageDigest.getInstance("MD5").digest(bytes).joinToString("") { "%02x".format(it) }

    fun file(bytes: ByteArray): String = md5(bytes)

    /** RomM's `hash_zip_contents`: md5 over "name:md5(content)" lines of the sorted entries. */
    fun zipContents(entries: List<ArchiveEntry>): String =
        md5(entries.sortedBy { it.name }.joinToString("\n") { "${it.name}:${md5(it.data)}" }.toByteArray())
}

object SaveArchive {
    // Far past any real save set; stops a hostile archive from exhausting memory.
    private const val MAX_ENTRIES = 2000
    private const val MAX_TOTAL_BYTES = 256L * 1024 * 1024

    fun write(entries: List<ArchiveEntry>): ByteArray {
        val bytes = ByteArrayOutputStream()
        ZipOutputStream(bytes).use { zip ->
            for (entry in entries.sortedBy { it.name }) {
                zip.putNextEntry(ZipEntry(entry.name))
                zip.write(entry.data)
                zip.closeEntry()
            }
        }
        return bytes.toByteArray()
    }

    /** Reads the file entries of an archive. Throws if it isn't one or is too large. */
    fun read(bytes: ByteArray): List<ArchiveEntry> {
        val entries = mutableListOf<ArchiveEntry>()
        var total = 0L
        ZipInputStream(ByteArrayInputStream(bytes)).use { zip ->
            while (true) {
                val entry = zip.nextEntry ?: break
                if (entry.isDirectory) continue
                require(entries.size < MAX_ENTRIES) { "Too many entries in save archive" }
                val data = zip.readBytes()
                total += data.size
                require(total <= MAX_TOTAL_BYTES) { "Save archive too large" }
                entries.add(ArchiveEntry(entry.name, data))
            }
        }
        // Anything else, such as a sign-in page, reads as an archive without entries.
        require(entries.isNotEmpty()) { "Not a save archive" }
        return entries
    }
}

enum class SyncAction { NOTHING, DOWNLOAD, UPLOAD, CONFLICT }

object SyncDecision {
    /**
     * Compares the device's copy, RomM's newest copy and the copy both last agreed on, each by
     * content hash (null when that side has none).
     */
    fun decide(local: String?, remote: String?, synced: String?): SyncAction = when {
        local == remote -> SyncAction.NOTHING
        local == null -> SyncAction.DOWNLOAD
        remote == null -> SyncAction.UPLOAD
        synced == local -> SyncAction.DOWNLOAD
        synced == remote -> SyncAction.UPLOAD
        else -> SyncAction.CONFLICT
    }
}

/** A save or state as RomM's API returns it. */
@Serializable
data class RemoteAsset(
    val id: Long,
    @SerialName("file_name") val fileName: String,
    val emulator: String? = null,
    val slot: String? = null,
    @SerialName("content_hash") val contentHash: String? = null,
    @SerialName("updated_at") val updatedAt: String? = null,
    @SerialName("file_size_bytes") val sizeBytes: Long? = null,
)

/**
 * The names a game's saves may carry on RomM: [own] ones, and those of the [others], the different
 * versions of the game under the same RomM ROM.
 */
data class GameNames(val own: Set<String>, val others: Set<String>) {
    /** Whether the name is another version's; a name that matches neither may be an older one of ours. */
    fun belongsToAnother(fileName: String): Boolean {
        fun longest(names: Set<String>) = names.filter { fileName.startsWith(it) }.maxOfOrNull { it.length } ?: 0
        return longest(others) > longest(own)
    }
}

object RemoteSelection {
    /** RomM's emulator tag for this app's saves and states; the host sets it through its SaveAdapter. */
    @Volatile var emulator: String = "dolphin"

    // "GAMEID.s03", or with a capture stamp before the slot: "GAMEID [stamp].s03".
    private val STATE_SLOT = Regex("""\.s(\d{2})$""")

    fun newestFirst(): Comparator<RemoteAsset> =
        compareByDescending<RemoteAsset> { asset ->
            asset.updatedAt?.let { runCatching { OffsetDateTime.parse(it).toInstant() }.getOrNull() }
        }.thenByDescending { it.id }

    private fun isOurs(asset: RemoteAsset) = asset.emulator.equals(emulator, ignoreCase = true)

    fun savesNewestFirst(saves: List<RemoteAsset>, names: GameNames? = null): List<RemoteAsset> =
        saves.filter { isOurs(it) && names?.belongsToAnother(it.fileName) != true }.sortedWith(newestFirst())

    fun statesInSlot(states: List<RemoteAsset>, gameId: String, slot: Int): List<RemoteAsset> =
        states.filter { isOurs(it) && it.fileName.startsWith(gameId) && slotOf(it) == slot }
            .sortedWith(newestFirst())

    private fun slotOf(asset: RemoteAsset): Int? = STATE_SLOT.find(asset.fileName)?.groupValues?.get(1)?.toInt()

    fun newestStatesBySlot(states: List<RemoteAsset>, gameId: String): Map<Int, RemoteAsset> =
        states.filter { isOurs(it) && it.fileName.startsWith(gameId) }
            .mapNotNull { asset -> slotOf(asset)?.let { it to asset } }
            .groupBy({ it.first }, { it.second })
            .mapValues { (_, assets) -> assets.sortedWith(newestFirst()).first() }
}

/**
 * One save set's hashes on the device: its own copy, the copy it last agreed on with RomM, and the
 * RomM version the player turned down. Null when there is none.
 */
data class SetStatus(val local: String?, val synced: String?, val declined: String?)

@Serializable
data class OfferedVersion(val id: Long, val updatedAt: String?, val sizeBytes: Long?, val onThor: Boolean)

@Serializable
data class OfferedState(val slot: Int, val version: OfferedVersion, val thorHasState: Boolean)

/** What the save picker shows. An empty [saves] hides the in-game save section. */
@Serializable
data class SaveOffer(
    val title: String,
    val anytime: Boolean,
    val saves: List<OfferedVersion>,
    val thorHasSave: Boolean,
    val preselectedSave: Long?,
    val states: List<OfferedState>,
    val statesChecked: Boolean,
)

/** The player's answer: a RomM save version (null keeps the device's or takes none) and state slots. */
@Serializable
data class SaveSelection(val saveId: Long?, val stateSlots: Set<Int>) {
    companion object {
        val NONE = SaveSelection(null, emptySet())
    }
}

/** What to do with one save set once the player has chosen. */
data class ChoicePlan(
    val uploadLocalFirst: Boolean,
    val download: RemoteAsset?,
    /** Record as the copy last agreed on; null leaves it. */
    val syncedAfter: String?,
    /** Record as turned down; null clears it. */
    val declined: String?,
)

object SavePicker {
    const val MAX_VERSIONS = 20

    /**
     * What to offer for a game, or null when there's nothing to ask. Before boot ([anytime] false)
     * that's RomM versions the device hasn't seen, or anything at all when the device has no save and
     * no states, minus versions the player turned down. From the menu it's everything RomM has.
     */
    fun offer(
        title: String,
        anytime: Boolean,
        save: SetStatus,
        saves: List<RemoteAsset>,
        states: Map<Int, SetStatus>,
        newestStates: Map<Int, RemoteAsset>,
    ): SaveOffer? {
        val versions = RemoteSelection.savesNewestFirst(saves)
        val newest = versions.firstOrNull()
        val thorEmpty = save.local == null && states.values.all { it.local == null }
        fun wanted(asset: RemoteAsset, status: SetStatus): Boolean {
            val hash = asset.contentHash
            return if (thorEmpty) hash == null || hash != status.declined
            else hash != null && hash != status.local && hash != status.synced && hash != status.declined
        }
        fun statusOf(slot: Int) = states[slot] ?: SetStatus(null, null, null)
        fun offered(asset: RemoteAsset, local: String?) =
            OfferedVersion(asset.id, asset.updatedAt, asset.sizeBytes, asset.contentHash != null && asset.contentHash == local)

        val saveOffered = newest != null && (anytime || wanted(newest, save))
        val slots = newestStates.toSortedMap().filter { (slot, asset) -> anytime || wanted(asset, statusOf(slot)) }
        if (!saveOffered && slots.isEmpty()) return null

        val listed = if (saveOffered) versions.take(MAX_VERSIONS) else emptyList()
        val preselected = when {
            newest == null || !saveOffered -> null
            !anytime -> newest.id
            else -> listed.firstOrNull { it.contentHash != null && it.contentHash == save.local }?.id
                ?: if (save.local != null) null else newest.id
        }
        return SaveOffer(
            title = title,
            anytime = anytime,
            saves = listed.map { offered(it, save.local) },
            thorHasSave = save.local != null,
            preselectedSave = preselected,
            states = slots.map { (slot, asset) ->
                OfferedState(slot, offered(asset, statusOf(slot).local), statusOf(slot).local != null)
            },
            statesChecked = !anytime,
        )
    }

    /**
     * The transfers and bookkeeping for one save set: [chosen] is the RomM version picked (null keeps
     * the device's copy or takes none), [remote] all of RomM's versions of the set. Whenever the
     * device keeps a copy, RomM's newest is recorded as agreed on, so the device's copy uploads on
     * exit and becomes the newest everywhere.
     */
    fun plan(chosen: RemoteAsset?, localHash: String?, remote: List<RemoteAsset>): ChoicePlan {
        val newestHash = remote.sortedWith(RemoteSelection.newestFirst()).firstOrNull()?.contentHash
        if (chosen == null) {
            return if (localHash != null) ChoicePlan(false, null, newestHash, null)
            else ChoicePlan(false, null, null, newestHash)
        }
        val sameAsThor = chosen.contentHash != null && chosen.contentHash == localHash
        val uploadFirst = localHash != null && !sameAsThor && remote.none { it.contentHash == localHash }
        return ChoicePlan(
            uploadLocalFirst = uploadFirst,
            download = if (sameAsThor) null else chosen,
            syncedAfter = if (uploadFirst) localHash else newestHash,
            declined = null,
        )
    }
}

/** Reads and replaces a game's save files on the device; which files those are is the host's call. */
object SaveSets {
    private const val OLD_SUFFIX = ".romm-old"

    fun readEntries(members: List<SaveMember>): List<ArchiveEntry> =
        members.map { ArchiveEntry(it.name, it.file.readBytes()) }

    /** The set without what a restore that was killed midway left beside it. */
    fun withoutLeftovers(members: List<SaveMember>): List<SaveMember> =
        members.filterNot { it.name.endsWith(PARTIAL_SUFFIX) || it.name.endsWith(OLD_SUFFIX) }

    /**
     * Replaces the game's current files with the archive's. Refuses (and changes nothing) if the
     * archive is empty or any member isn't one this game's set may contain; throws, with the current
     * files back in place, if the new ones can't be written.
     */
    fun apply(
        root: File,
        current: List<SaveMember>,
        incoming: List<ArchiveEntry>,
        allowed: (String) -> Boolean,
    ): Boolean {
        if (incoming.isEmpty() || incoming.any { !allowed(it.name) }) return false
        val undo = ArrayDeque<() -> Unit>()
        try {
            // Everything is written before the current files move, so a full device changes nothing.
            val targets = incoming.map { entry ->
                File(root, entry.name).also { target ->
                    target.parentFile?.mkdirs()
                    val partial = target.hiddenSibling(PARTIAL_SUFFIX)
                    undo.addFirst { partial.delete() }
                    partial.writeBytes(entry.data)
                }
            }
            for (member in current) {
                val old = member.file.hiddenSibling(OLD_SUFFIX)
                member.file.moveTo(old)
                undo.addFirst { old.renameTo(member.file) }
            }
            for (target in targets) {
                target.hiddenSibling(PARTIAL_SUFFIX).moveTo(target)
                undo.addFirst { target.delete() }
            }
        } catch (e: IOException) {
            undo.forEach { it() }
            throw e
        }
        for (member in current) member.file.hiddenSibling(OLD_SUFFIX).delete()
        return true
    }

    /** A relative archive name with no empty, "." or ".." segment and no backslash. */
    fun isSafeRelative(name: String): Boolean =
        !name.startsWith("/") && !name.contains('\\') &&
            name.split('/').none { it.isEmpty() || it == "." || it == ".." }
}

/**
 * Tracks, per game, the RomM download that must finish before the host boots it. A finished download
 * lets exactly one boot through, provided it finished less than [freshForMs] ago.
 */
class BootHolds(private val now: () -> Long, private val freshForMs: Long) {
    enum class Hold { START, WAIT, PROCEED }

    private class Entry(var resume: () -> Unit, var finishedAt: Long? = null)

    private val entries = HashMap<String, Entry>()

    /** [resume] replaces any earlier one for [key] and is handed back by [finished]. */
    @Synchronized
    fun hold(key: String, resume: () -> Unit): Hold {
        val entry = entries[key]
        val finishedAt = entry?.finishedAt
        return when {
            entry == null -> start(key, resume)
            finishedAt == null -> Hold.WAIT.also { entry.resume = resume }
            now() - finishedAt < freshForMs -> Hold.PROCEED.also { entries.remove(key) }
            else -> start(key, resume)
        }
    }

    /** Marks the download for [key] finished; returns the resume to run, if a boot is waiting. */
    @Synchronized
    fun finished(key: String): (() -> Unit)? {
        val entry = entries[key] ?: return null
        entry.finishedAt = now()
        return entry.resume
    }

    private fun start(key: String, resume: () -> Unit): Hold {
        entries[key] = Entry(resume)
        return Hold.START
    }
}
