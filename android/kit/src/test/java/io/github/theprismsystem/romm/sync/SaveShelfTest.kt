// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm.sync

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertThrows
import org.junit.Assert.assertTrue
import org.junit.Assume.assumeTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import java.io.File
import java.io.IOException
import java.nio.file.Files
import java.nio.file.Path

class SaveShelfTest {
    @get:Rule
    val temp = TemporaryFolder()

    /** A host with one memory card folder and two state slots, like Dolphin's. */
    private inner class Host : SaveAdapter {
        override val emulator = "test"
        override val stateSlots = 2
        override fun target(path: String): SaveTarget? = null
        override fun saveRoot(target: SaveTarget) = File(temp.root, "user")
        override fun saveMembers(target: SaveTarget) =
            (File(saveRoot(target), "card").walkTopDown().filter { it.isFile && it.name.startsWith(target.key) })
                .map { SaveMember(it.relativeTo(saveRoot(target)).invariantSeparatorsPath, it) }.sortedBy { it.name }.toList()
        override fun accepts(target: SaveTarget, entryName: String) = true
        override fun stateFile(target: SaveTarget, slot: Int) = File(temp.root, "user/states/${target.key}.s0$slot")
    }

    private val host = Host()
    private val store = SyncStateStore({ File(temp.root, "RomM/sync-state.json") }) { error(it) }
    private val shelf = SaveShelf({ File(temp.root, "RomM/shelf") }, { host }, store)
    private val original = SaveTarget("GXXE01", 1, "Original", "Original")
    private val hack = SaveTarget("GXXE01", 2, "Hack", "Hack")

    private fun card(name: String) = File(temp.root, "user/card/$name")
    private fun write(file: File, text: String) = file.run { parentFile!!.mkdirs(); writeText(text) }
    private fun saves(target: SaveTarget) = shelf.members(target).associate { it.name to it.file.readText() }
    private fun state(target: SaveTarget, slot: Int) = shelf.stateFile(target, slot)!!.takeIf { it.isFile }?.readText()

    @Test
    fun givesEachGameItsOwnSaves() {
        shelf.claim(original)
        write(card("GXXE01.gci"), "original")
        write(host.stateFile(original, 1), "original state")

        shelf.claim(hack)
        assertEquals(emptyMap<String, String>(), saves(hack))
        assertFalse(card("GXXE01.gci").exists())
        assertFalse(host.stateFile(hack, 1).exists())
        write(card("GXXE01.gci"), "hack")

        shelf.claim(original)
        assertEquals("original", card("GXXE01.gci").readText())
        assertEquals("original state", host.stateFile(original, 1).readText())

        shelf.claim(hack)
        assertEquals("hack", card("GXXE01.gci").readText())
        assertFalse(host.stateFile(hack, 1).exists())
    }

    @Test
    fun findsTheSavesOfAGameThatIsNotInPlace() {
        shelf.claim(original)
        write(card("GXXE01.gci"), "original")
        write(host.stateFile(original, 2), "original state")
        shelf.claim(hack)
        write(card("GXXE01.gci"), "hack")

        assertEquals(mapOf("card/GXXE01.gci" to "original"), saves(original))
        assertEquals("original state", state(original, 2))
        assertEquals(mapOf("card/GXXE01.gci" to "hack"), saves(hack))
        assertEquals(null, state(hack, 2))
    }

    @Test
    fun aSavePutOnTheShelfIsThereWhenTheGameStarts() {
        shelf.claim(original)
        write(card("GXXE01.gci"), "original")
        SaveSets.apply(shelf.root(hack), shelf.members(hack), listOf(ArchiveEntry("card/GXXE01.gci", "picked".toByteArray()))) { true }
        assertEquals("original", card("GXXE01.gci").readText())

        shelf.claim(hack)
        assertEquals("picked", card("GXXE01.gci").readText())
    }

    @Test
    fun theDiscsOfAGameShareItsSaves() {
        shelf.claim(original)
        write(card("GXXE01.gci"), "disc 1")
        val disc2 = SaveTarget("GXXE01", 3, "Original", "Original (Disc 2)", savesOf = 1)

        shelf.claim(disc2)
        assertEquals("disc 1", card("GXXE01.gci").readText())
        write(card("GXXE01.gci"), "disc 2")

        shelf.claim(hack)
        shelf.claim(original)
        assertEquals("disc 2", card("GXXE01.gci").readText())
    }

    @Test
    fun otherGamesStayWhereTheyAre() {
        shelf.claim(original)
        write(card("GXXE01.gci"), "original")
        write(card("GALE01.gci"), "another game")
        shelf.claim(SaveTarget("GALE01", 9, "Another", "Another"))
        assertEquals("original", card("GXXE01.gci").readText())
        shelf.claim(hack)
        assertEquals("another game", card("GALE01.gci").readText())
    }

    @Test
    fun savesFromBeforeGamesWereKeptApartBelongToTheGameThatSyncedThem() {
        write(card("GXXE01.gci"), "original")
        store.update { it.copy(synced = mapOf(SyncStateStore.savesKey(original) to "hash")) }
        shelf.claim(hack)
        assertEquals(mapOf("card/GXXE01.gci" to "original"), saves(original))
        assertEquals(emptyMap<String, String>(), saves(hack))
    }

    @Test
    fun syncedStatesAloneAlsoTellWhoseSavesTheyAre() {
        write(host.stateFile(original, 1), "original state")
        store.update { it.copy(synced = mapOf(SyncStateStore.stateKey(original, 1) to "hash")) }
        shelf.claim(hack)
        assertEquals("original state", state(original, 1))
        assertEquals(null, state(hack, 1))
    }

    @Test
    fun savesThatNoGameSyncedBelongToTheOneThatStarts() {
        write(card("GXXE01.gci"), "found")
        shelf.claim(hack)
        assertEquals(mapOf("card/GXXE01.gci" to "found"), saves(hack))
    }

    @Test
    fun anInterruptedSwapIsFinishedAtTheNextStart() {
        shelf.claim(original)
        write(card("GXXE01.gci"), "one")
        write(card("GXXE01-2.gci"), "two")
        // Killed after the first of the two files had moved.
        val moved = File(shelf.shelved(original), "saves/card/GXXE01.gci")
        moved.parentFile!!.mkdirs()
        assertTrue(card("GXXE01.gci").renameTo(moved))

        shelf.claim(original)
        assertEquals(mapOf("card/GXXE01-2.gci" to "two", "card/GXXE01.gci" to "one"), saves(original))
    }

    @Test
    fun aFileInPlaceIsNeverReplacedByAnOlderOneFromTheShelf() {
        shelf.claim(original)
        write(card("GXXE01.gci"), "newer")
        write(File(shelf.shelved(original), "saves/card/GXXE01.gci"), "older")
        shelf.claim(original)
        assertEquals("newer", card("GXXE01.gci").readText())
    }

    @Test
    fun movesSavesBetweenStorages() {
        val memory = File("/dev/shm")
        assumeTrue(memory.canWrite() && memory.toPath().fileSystemStore() != temp.root.toPath().fileSystemStore())
        val elsewhere = Files.createTempDirectory(memory.toPath(), "shelf").toFile()
        try {
            val shelf = SaveShelf({ elsewhere }, { host }, store)
            shelf.claim(original)
            write(card("GXXE01.gci"), "original")
            shelf.claim(hack)
            assertFalse(card("GXXE01.gci").exists())
            shelf.claim(original)
            assertEquals("original", card("GXXE01.gci").readText())
        } finally {
            elsewhere.deleteRecursively()
        }
    }

    private fun Path.fileSystemStore() = Files.getFileStore(this).name()

    @Test
    fun leavesNoEmptyFoldersInsideASave() {
        shelf.claim(original)
        write(card("GXXE01/slot0/data"), "a")
        write(card("GXXE01/index"), "b")
        val members = listOf("card/GXXE01/index", "card/GXXE01/slot0/data").map { SaveMember(it, File(temp.root, "user/$it")) }
        val nested = object : SaveAdapter by host {
            override fun saveMembers(target: SaveTarget) = members.filter { it.file.isFile }
        }
        SaveShelf({ File(temp.root, "RomM/shelf") }, { nested }, store).claim(hack)
        assertTrue(card("GXXE01").isDirectory)
        assertEquals(emptyList<String>(), card("GXXE01").list()!!.toList())
    }

    /** Keeps its saves where files can't reach, so it works on copies of them. */
    private inner class CopyingHost : SaveAdapter by Host() {
        var kept = emptyMap<String, String>()
        var full = false

        override fun load(target: SaveTarget) {
            saveMembers(target).forEach { it.file.delete() }
            kept.forEach { (name, text) -> write(File(saveRoot(target), name), text) }
        }

        override fun store(target: SaveTarget) {
            if (full) throw IOException("No space left")
            kept = saveMembers(target).associate { it.name to it.file.readText() }
        }
    }

    @Test
    fun swapsTheSavesOfAHostThatCopiesThem() {
        val copying = CopyingHost()
        val shelf = SaveShelf({ File(temp.root, "RomM/shelf") }, { copying }, store)
        shelf.claim(original)
        copying.kept = mapOf("card/GXXE01.gci" to "original")

        shelf.claim(hack)
        assertEquals(emptyMap<String, String>(), copying.kept)
        copying.kept = mapOf("card/GXXE01.gci" to "hack")

        shelf.claim(original)
        assertEquals(mapOf("card/GXXE01.gci" to "original"), copying.kept)
    }

    @Test
    fun keepsOwnersApartWhenSavesCannotBeCopiedBack() {
        val copying = CopyingHost()
        val shelf = SaveShelf({ File(temp.root, "RomM/shelf") }, { copying }, store)
        shelf.claim(original)
        copying.kept = mapOf("card/GXXE01.gci" to "original")

        copying.full = true
        assertThrows(IOException::class.java) { shelf.claim(hack) }
        copying.full = false

        shelf.claim(hack)
        assertEquals(emptyMap<String, String>(), copying.kept)
        shelf.claim(original)
        assertEquals(mapOf("card/GXXE01.gci" to "original"), copying.kept)
    }
}
