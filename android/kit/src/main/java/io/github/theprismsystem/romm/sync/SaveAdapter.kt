// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm.sync

import kotlinx.serialization.Serializable
import java.io.File

/**
 * A game whose saves sync with RomM. [key] names the game on the device (a game ID or title ID),
 * [baseName] names its files on RomM, and [detail] carries whatever else the host needs to find the
 * save again later (it is stored with saves waiting to upload). [savesOf] is the ROM whose saves the
 * game continues when they aren't its own, as with the later discs of a game.
 */
@Serializable
data class SaveTarget(
    val key: String,
    val romId: Long,
    val title: String,
    val baseName: String,
    val detail: String = "",
    val savesOf: Long? = null,
) {
    /** The ROM the saves on the device belong to. */
    val owner: Long get() = savesOf ?: romId
}

/** Where a host keeps a game's saves. */
interface SaveAdapter {
    /** RomM's emulator tag for this host's saves and states, such as "eden". */
    val emulator: String

    /** The number of save state slots synced; 0 when the host has no states to sync. */
    val stateSlots: Int get() = 0

    /** The numbers of those slots. */
    val slotNumbers: IntRange get() = 1..stateSlots

    /** The game at [path] if its saves sync with RomM; null for a game RomM doesn't have. */
    fun target(path: String): SaveTarget?

    /** The folder the archive's entry names are relative to. */
    fun saveRoot(target: SaveTarget): File

    /** The files that make up the game's in-game save. */
    fun saveMembers(target: SaveTarget): List<SaveMember>

    /** Whether an archive entry may be written for this game. */
    fun accepts(target: SaveTarget, entryName: String): Boolean

    /** The save state file of one of the [slotNumbers]. */
    fun stateFile(target: SaveTarget, slot: Int): File? = null

    /**
     * The name a save state is uploaded under. It has to start with the target's key and end in the
     * slot, as in `GAMEID.s03`.
     */
    fun stateName(target: SaveTarget, slot: Int): String = checkNotNull(stateFile(target, slot)).name

    /** The name the in-game save is uploaded under. */
    fun saveFileName(target: SaveTarget): String = "${target.baseName}.saves.zip"

    /**
     * For a host whose saves aren't plain files, such as in a folder that was picked through Android's
     * document system: copies the game's saves to where [saveMembers] and [stateFile] say they are.
     * Called before they are read or replaced.
     */
    fun load(target: SaveTarget) {}

    /** Copies them back, with what was removed. Called after they were replaced or moved. */
    fun store(target: SaveTarget) {}
}
