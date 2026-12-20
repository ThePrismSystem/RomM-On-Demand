// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm.sync

import io.github.theprismsystem.romm.writeAtomically
import java.io.File
import java.io.IOException

/**
 * Keeps apart the saves of games that the host stores in the same place, such as a hack and its
 * original with the same game ID. The host's folders hold those of the game started last, and the
 * others wait in [shelf]. A swap that is cut short loses nothing, and the next [claim] finishes it.
 */
internal class SaveShelf(
    private val shelf: () -> File,
    private val adapter: () -> SaveAdapter,
    private val remembered: SyncStateStore,
) {
    /** Puts the game's saves and states in the host's folders, and those of another game away. */
    @Synchronized
    fun claim(target: SaveTarget) {
        adapter().load(target)
        val owner = ownerOf(target)
        if (owner != target.owner) {
            putAway(target, folder(target.key, owner))
            adapter().store(target) // before the new owner is recorded, or it would get these saves
        }
        remembered.update { it.copy(inPlace = it.inPlace + (target.key to target.owner)) }
        if (remembered.read().inPlace[target.key] != target.owner) {
            putBack(target, folder(target.key, owner))
            adapter().store(target)
            throw IOException("Could not record whose saves are in place")
        }
        putBack(target, shelved(target))
        adapter().store(target)
    }

    /** Reads the saves from where the host keeps them, if that is somewhere else than in its folders. */
    @Synchronized
    fun load(target: SaveTarget) = adapter().load(target)

    /** Lets [action] change the game's saves, wherever they are. */
    @Synchronized
    fun change(target: SaveTarget, action: () -> Unit) {
        adapter().load(target)
        action()
        adapter().store(target)
    }

    /** The folder the names of the game's save files are relative to. */
    fun root(target: SaveTarget): File =
        if (isInPlace(target)) adapter().saveRoot(target) else File(shelved(target), SAVES)

    fun shelved(target: SaveTarget): File = folder(target.key, target.owner)

    /** The files of the game's save, wherever they are. */
    @Synchronized
    fun members(target: SaveTarget): List<SaveMember> =
        if (isInPlace(target)) SaveSets.withoutLeftovers(adapter().saveMembers(target))
        else SaveSets.withoutLeftovers(filesIn(File(shelved(target), SAVES)))

    @Synchronized
    fun entries(target: SaveTarget): List<ArchiveEntry> = SaveSets.readEntries(members(target))

    /** The file of a save state slot, whether it exists or not. */
    fun stateFile(target: SaveTarget, slot: Int): File? =
        adapter().stateFile(target, slot)?.let { if (isInPlace(target)) it else File(shelved(target), "$STATES/${it.name}") }

    @Synchronized
    fun state(target: SaveTarget, slot: Int): ByteArray? = stateFile(target, slot)?.takeIf { it.isFile }?.readBytes()

    private fun isInPlace(target: SaveTarget): Boolean = ownerOf(target) == target.owner

    /**
     * The ROM whose saves are in the host's folders. Before that was recorded, they belong to the
     * only other game that has synced them, if this one never has.
     */
    private fun ownerOf(target: SaveTarget): Long {
        val state = remembered.read()
        state.inPlace[target.key]?.let { return it }
        val synced = state.romsWithSaves(target.key)
        return if (target.romId !in synced && synced.size == 1) synced.single() else target.owner
    }

    private fun folder(key: String, owner: Long) = File(shelf(), "$key/$owner")

    private fun states(target: SaveTarget): List<File> =
        adapter().slotNumbers.mapNotNull { adapter().stateFile(target, it) }

    private fun putAway(target: SaveTarget, to: File) {
        val saves = SaveSets.withoutLeftovers(adapter().saveMembers(target))
        for (save in saves) move(save.file, File(to, "$SAVES/${save.name}"))
        removeEmptyFolders(saves.mapNotNull { it.file.parentFile })
        for (state in states(target)) if (state.isFile) move(state, File(to, "$STATES/${state.name}"))
    }

    /** A file that is in place already is newer than the one on the shelf, and stays. */
    private fun putBack(target: SaveTarget, from: File) {
        val root = adapter().saveRoot(target)
        for (save in filesIn(File(from, SAVES))) File(root, save.name).let { if (!it.exists()) move(save.file, it) }
        for (state in states(target)) {
            val waiting = File(from, "$STATES/${state.name}")
            if (waiting.isFile && !state.exists()) move(waiting, state)
        }
        from.walkBottomUp().filter { it.isDirectory }.forEach { it.delete() } // only the empty ones
    }

    private fun move(from: File, to: File) {
        to.parentFile?.mkdirs()
        if (from.renameTo(to)) return
        // The shelf can be on another storage than the saves, such as an SD card.
        to.writeAtomically(from.readBytes())
        if (!from.delete()) throw IOException("Could not move ${from.path}")
    }

    private fun filesIn(folder: File): List<SaveMember> =
        folder.walkTopDown().filter { it.isFile }
            .map { SaveMember(it.relativeTo(folder).invariantSeparatorsPath, it) }
            .sortedBy { it.name }.toList()

    /** Removes the folders a save leaves empty, up to the one that held all of it. */
    private fun removeEmptyFolders(folders: List<File>) {
        val top = folders.reduceOrNull { a, b -> generateSequence(a) { it.parentFile }.first { b.startsWith(it) } } ?: return
        for (folder in folders) {
            var next: File? = folder
            while (next != null && next != top && next.delete()) next = next.parentFile
        }
    }

    private companion object {
        const val SAVES = "saves"
        const val STATES = "states"
    }
}
