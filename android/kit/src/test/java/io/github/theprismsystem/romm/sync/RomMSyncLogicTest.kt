// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm.sync

import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertThrows
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import java.io.File
import java.io.IOException

class RomMHashTest {
    @Test
    fun matchesRomMsZipContentHash() {
        // Value computed by RomM 5.5.2 (hash_zip_contents) for this exact archive content.
        val entries = listOf(ArchiveEntry("GC/USA/Card A/01-GTSE-test.gci", "GTSE01save-bytes-1".toByteArray()))
        assertEquals("ee5982b7555f629990cd5cbff1cc26cf", RomMHash.zipContents(entries))
    }

    @Test
    fun zipHashIgnoresEntryOrder() {
        val a = ArchiveEntry("b", byteArrayOf(1))
        val b = ArchiveEntry("a", byteArrayOf(2))
        assertEquals(RomMHash.zipContents(listOf(a, b)), RomMHash.zipContents(listOf(b, a)))
    }

    @Test
    fun matchesRomMsPlainFileHash() {
        assertEquals("678ee8543f144abb7815eb7aa195c5a6", RomMHash.file("state-bytes-slot3".toByteArray()))
    }

    @Test
    fun archivesRoundTripAndHashTheSame() {
        val entries = listOf(
            ArchiveEntry("title/00010000/52545345/data/banner.bin", byteArrayOf(1, 2, 3)),
            ArchiveEntry("title/00010000/52545345/data/save.dat", ByteArray(5000) { it.toByte() }),
        )
        val read = SaveArchive.read(SaveArchive.write(entries))
        assertEquals(entries.map { it.name }, read.map { it.name })
        assertArrayEquals(entries[1].data, read[1].data)
        assertEquals(RomMHash.zipContents(entries), RomMHash.zipContents(read))
    }

    @Test
    fun whatIsNotAnArchiveIsRefused() {
        for (other in listOf("<html>Sign in</html>".toByteArray(), ByteArray(0), SaveArchive.write(emptyList()))) {
            assertThrows(IllegalArgumentException::class.java) { SaveArchive.read(other) }
        }
    }
}

class SyncDecisionTest {
    @Test
    fun inSyncWhenBothSidesMatch() {
        assertEquals(SyncAction.NOTHING, SyncDecision.decide(local = "a", remote = "a", synced = null))
        assertEquals(SyncAction.NOTHING, SyncDecision.decide(local = null, remote = null, synced = "x"))
    }

    @Test
    fun takesWhicheverSideIsTheOnlyOneWithASave() {
        assertEquals(SyncAction.DOWNLOAD, SyncDecision.decide(local = null, remote = "r", synced = null))
        assertEquals(SyncAction.UPLOAD, SyncDecision.decide(local = "l", remote = null, synced = null))
    }

    @Test
    fun followsTheSideThatChangedSinceTheLastSync() {
        assertEquals(SyncAction.DOWNLOAD, SyncDecision.decide(local = "old", remote = "new", synced = "old"))
        assertEquals(SyncAction.UPLOAD, SyncDecision.decide(local = "new", remote = "old", synced = "old"))
    }

    @Test
    fun conflictsWhenBothChangedOrNeverSynced() {
        assertEquals(SyncAction.CONFLICT, SyncDecision.decide(local = "l", remote = "r", synced = "s"))
        assertEquals(SyncAction.CONFLICT, SyncDecision.decide(local = "l", remote = "r", synced = null))
    }
}

class RemoteSelectionTest {
    private fun asset(id: Long, name: String, emulator: String? = "dolphin", updated: String, hash: String = "h$id") =
        RemoteAsset(id = id, fileName = name, emulator = emulator, contentHash = hash, updatedAt = updated)

    @Test
    fun picksTheNewestDolphinSave() {
        val saves = listOf(
            asset(1, "Game.saves [1].zip", updated = "2026-12-17T11:29:23+00:00"),
            asset(2, "Game.saves [2].zip", updated = "2026-12-17T12:00:00.5+00:00"),
            asset(3, "Game.srm", emulator = "mgba", updated = "2026-12-18T00:00:00+00:00"),
        )
        assertEquals(2L, RemoteSelection.savesNewestFirst(saves).firstOrNull()?.id)
        assertNull(RemoteSelection.savesNewestFirst(emptyList()).firstOrNull())
    }

    @Test
    fun keepsOnlyTheSavesOfTheEmulatorTheHostSet() {
        val saves = listOf(
            asset(1, "a.zip", emulator = "dolphin", updated = "2026-12-17T12:00:00+00:00"),
            asset(2, "b.zip", emulator = "eden", updated = "2026-12-17T11:00:00+00:00"),
        )
        RemoteSelection.emulator = "eden"
        try {
            assertEquals(listOf(2L), RemoteSelection.savesNewestFirst(saves).map { it.id })
        } finally {
            RemoteSelection.emulator = "dolphin"
        }
    }

    @Test
    fun leavesOutTheSavesOfAnotherVersionOfTheGame() {
        val saves = listOf(
            asset(1, "Kirby (USA).saves [1].zip", updated = "2026-12-17T10:00:00+00:00"),
            asset(2, "Kirby (USA) (Rev 1).saves [2].zip", updated = "2026-12-17T11:00:00+00:00"),
            asset(3, "Kirby (Europe).saves [3].zip", updated = "2026-12-17T12:00:00+00:00"),
            asset(4, "Renamed since.saves [4].zip", updated = "2026-12-17T13:00:00+00:00"),
        )
        val others = setOf("Kirby (Europe)", "GKYP01", "Kirby (USA) (Rev 1)", "GKYE02")
        assertEquals(
            listOf(4L, 1L),
            RemoteSelection.savesNewestFirst(saves, GameNames(setOf("Kirby (USA)", "GKYE01"), others)).map { it.id },
        )
        // Seen from the other version, whose name the first one's is a part of.
        assertEquals(
            listOf(4L, 2L),
            RemoteSelection.savesNewestFirst(
                saves, GameNames(setOf("Kirby (USA) (Rev 1)"), setOf("Kirby (USA)", "Kirby (Europe)")),
            ).map { it.id },
        )
    }

    @Test
    fun groupsStatesBySlotForThisGame() {
        val states = listOf(
            asset(1, "GALE01.s01", updated = "2026-12-17T10:00:00+00:00"),
            asset(2, "GALE01 [2026-12-17_11-00-00].s01", updated = "2026-12-17T11:00:00+00:00"),
            asset(3, "GALE01.s10", updated = "2026-12-17T09:00:00+00:00"),
            asset(4, "GALP01.s02", updated = "2026-12-17T09:00:00+00:00"),
            asset(5, "GALE01.s02", emulator = "other", updated = "2026-12-17T09:00:00+00:00"),
        )
        val bySlot = RemoteSelection.newestStatesBySlot(states, "GALE01")
        assertEquals(setOf(1, 10), bySlot.keys)
        assertEquals(2L, bySlot[1]?.id)
        assertEquals(3L, bySlot[10]?.id)
    }
}

class SaveSetsTest {
    @get:Rule
    val temp = TemporaryFolder()

    private fun inTitle(name: String) = name.startsWith("0100000000010000/") && SaveSets.isSafeRelative(name)

    @Test
    fun applyingASetReplacesTheGamesFilesOnly() {
        val root = temp.newFolder("save")
        val title = File(root, "0100000000010000").apply { mkdirs() }
        File(title, "old.bin").writeText("old")
        File(root, "0100000000020000").apply { mkdirs() }.let { File(it, "other.bin").writeText("keep") }

        val current = listOf(SaveMember("0100000000010000/old.bin", File(title, "old.bin")))
        val incoming = listOf(ArchiveEntry("0100000000010000/sub/new.bin", "new".toByteArray()))
        assertTrue(SaveSets.apply(root, current, incoming, ::inTitle))

        assertFalse(File(title, "old.bin").exists())
        assertEquals("new", File(title, "sub/new.bin").readText())
        assertEquals("keep", File(root, "0100000000020000/other.bin").readText())
    }

    private fun savedTitle(root: File): List<SaveMember> {
        val title = File(root, "0100000000010000").apply { mkdirs() }
        return listOf("a.bin", "b.bin").map { name ->
            SaveMember("0100000000010000/$name", File(title, name).apply { writeText("old $name") })
        }
    }

    private fun filesIn(root: File) =
        root.walkTopDown().filter { it.isFile }.associate { it.relativeTo(root).invariantSeparatorsPath to it.readText() }

    @Test
    fun anEmptySetNeverDeletesTheSave() {
        val root = temp.newFolder("save")
        val current = savedTitle(root)
        val before = filesIn(root)
        assertFalse(SaveSets.apply(root, current, emptyList(), ::inTitle))
        assertEquals(before, filesIn(root))
    }

    @Test
    fun aSetThatCannotBeWrittenLeavesTheSaveAsItWas() {
        val root = temp.newFolder("save")
        val current = savedTitle(root)
        val before = filesIn(root)
        val incoming = listOf(
            ArchiveEntry("0100000000010000/a.bin", "new".toByteArray()),
            ArchiveEntry("0100000000010000/b.bin/inside-a-file", "new".toByteArray()),
        )
        assertThrows(IOException::class.java) { SaveSets.apply(root, current, incoming, ::inTitle) }
        assertEquals(before, filesIn(root))
    }

    @Test
    fun aSetThatCannotBePutInPlaceLeavesTheSaveAsItWas() {
        val root = temp.newFolder("save")
        val current = savedTitle(root)
        File(root, "0100000000010000/c.bin/full").apply { parentFile!!.mkdirs() }.writeText("in the way")
        val before = filesIn(root)
        val incoming = listOf("a.bin", "c.bin").map { ArchiveEntry("0100000000010000/$it", "new".toByteArray()) }
        assertThrows(IOException::class.java) { SaveSets.apply(root, current, incoming, ::inTitle) }
        assertEquals(before, filesIn(root))
    }

    @Test
    fun filesAnInterruptedRestoreLeftBehindAreNotPartOfTheSave() {
        val root = temp.newFolder("save")
        val current = savedTitle(root)
        val left = listOf(".a.bin.romm-partial", ".a.bin.romm-old").map { name ->
            SaveMember("0100000000010000/$name", File(root, "0100000000010000/$name").apply { writeText("x") })
        }
        assertEquals(current, SaveSets.withoutLeftovers(current + left))
    }

    @Test
    fun refusesArchivesWithForeignMembers() {
        val root = temp.newFolder("save")
        val evil = listOf(ArchiveEntry("0100000000010000/../config.ini", byteArrayOf(1)))
        assertFalse(SaveSets.apply(root, emptyList(), evil, ::inTitle))
        assertFalse(File(root, "config.ini").exists())
    }

    @Test
    fun safeNamesStayInsideTheRoot() {
        assertTrue(SaveSets.isSafeRelative("a/b.bin"))
        for (bad in listOf("/a", "a/../b", "a//b", "./a", "a\\b", "")) assertFalse(bad, SaveSets.isSafeRelative(bad))
    }
}

class BootHoldsTest {
    private var now = 0L
    private val holds = BootHolds(now = { now }, freshForMs = 60_000)

    @Test
    fun firstBootOfAGameStartsTheDownload() {
        assertEquals(BootHolds.Hold.START, holds.hold("romm://1/a.iso") {})
    }

    @Test
    fun bootWaitsWhileTheDownloadRunsAndOnlyTheLatestResumeIsReturned() {
        val resumed = mutableListOf<String>()
        holds.hold("game") { resumed += "first" }
        assertEquals(BootHolds.Hold.WAIT, holds.hold("game") { resumed += "second" })
        holds.finished("game")?.invoke()
        assertEquals(listOf("second"), resumed)
    }

    @Test
    fun bootProceedsOnceAfterAFreshDownloadThenTheNextBootDownloadsAgain() {
        holds.hold("game") {}
        holds.finished("game")
        now += 59_000
        assertEquals(BootHolds.Hold.PROCEED, holds.hold("game") {})
        assertEquals(BootHolds.Hold.START, holds.hold("game") {})
    }

    @Test
    fun aStaleDownloadIsRepeated() {
        holds.hold("game") {}
        holds.finished("game")
        now += 61_000
        assertEquals(BootHolds.Hold.START, holds.hold("game") {})
    }

    @Test
    fun gamesAreHeldIndependently() {
        holds.hold("a") {}
        assertEquals(BootHolds.Hold.START, holds.hold("b") {})
        assertNull(holds.finished("c"))
    }
}
