// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm.sync

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class SavePickerTest {
    private val nothing = SetStatus(local = null, synced = null, declined = null)

    private fun save(id: Long, hash: String?, emulator: String = "dolphin") = RemoteAsset(
        id = id,
        fileName = "Game.saves.zip",
        emulator = emulator,
        contentHash = hash,
        updatedAt = "2026-12-17T10:%02d:00Z".format(id),
        sizeBytes = 100 + id,
    )

    private fun state(id: Long, slot: Int, hash: String?, gameId: String = "GKYE01") = RemoteAsset(
        id = id,
        fileName = "$gameId.s%02d".format(slot),
        emulator = "dolphin",
        contentHash = hash,
        updatedAt = "2026-12-17T10:%02d:00Z".format(id),
    )

    private fun offer(
        save: SetStatus = nothing,
        saves: List<RemoteAsset> = emptyList(),
        states: Map<Int, SetStatus> = emptyMap(),
        newestStates: Map<Int, RemoteAsset> = emptyMap(),
        anytime: Boolean = false,
    ) = SavePicker.offer("Game", anytime, save, saves, states, newestStates)

    @Test
    fun nothingNewMeansNoPicker() {
        assertNull(offer(SetStatus("a", "a", null), listOf(save(1, "a"))))
    }

    @Test
    fun aSaveFromAnotherDeviceIsOffered() {
        val offer = offer(SetStatus("a", "a", null), listOf(save(1, "a"), save(2, "b")))
        assertNotNull(offer)
        assertEquals(listOf(2L, 1L), offer!!.saves.map { it.id })
        assertEquals(2L, offer.preselectedSave)
        assertTrue(offer.thorHasSave)
        assertEquals(102L, offer.saves.first().sizeBytes)
    }

    @Test
    fun theThorsOwnUploadIsNotNew() {
        assertNull(offer(SetStatus("c", "b", null), listOf(save(1, "b"))))
    }

    @Test
    fun anEmptyThorIsOfferedEverything() {
        val offer = offer(
            saves = listOf(save(1, "b")),
            states = mapOf(3 to nothing),
            newestStates = mapOf(3 to state(5, 3, "s")),
        )!!
        assertEquals(listOf(1L), offer.saves.map { it.id })
        assertEquals(1L, offer.preselectedSave)
        assertFalse(offer.thorHasSave)
        assertEquals(listOf(3), offer.states.map { it.slot })
        assertFalse(offer.states.single().thorHasState)
        assertTrue(offer.statesChecked)
    }

    @Test
    fun aDeclinedVersionIsNotOfferedAgain() {
        assertNull(offer(SetStatus(null, null, "b"), listOf(save(1, "b"))))
    }

    @Test
    fun aNewerVersionAfterADeclineIsOfferedAgain() {
        val offer = offer(SetStatus(null, null, "b"), listOf(save(1, "b"), save(2, "c")))
        assertEquals(2L, offer!!.preselectedSave)
    }

    @Test
    fun aRemoteSaveWithoutHashIsOfferedOnlyToAnEmptyThor() {
        assertNotNull(offer(saves = listOf(save(1, null))))
        assertNull(offer(SetStatus("a", "a", null), listOf(save(1, null))))
    }

    @Test
    fun onlyNewStateSlotsAreListed() {
        val offer = offer(
            save = SetStatus("a", "a", null),
            saves = listOf(save(1, "a")),
            states = mapOf(1 to SetStatus("s", "s", null), 2 to SetStatus("t", "t", null)),
            newestStates = mapOf(1 to state(10, 1, "s"), 2 to state(11, 2, "u")),
        )!!
        assertEquals(listOf(2), offer.states.map { it.slot })
        assertTrue(offer.states.single().thorHasState)
        assertTrue(offer.saves.isEmpty())
    }

    @Test
    fun atMostTwentyVersionsAreListed() {
        val offer = offer(saves = (1L..25L).map { save(it, "h$it") })!!
        assertEquals(SavePicker.MAX_VERSIONS, offer.saves.size)
        assertEquals(25L, offer.saves.first().id)
        assertEquals(6L, offer.saves.last().id)
    }

    @Test
    fun otherEmulatorsSavesAreLeftOut() {
        assertNull(offer(saves = listOf(save(1, "b", emulator = "retroarch"))))
    }

    @Test
    fun anytimeListsEverythingAndPreselectsTheThorsVersion() {
        val offer = offer(
            save = SetStatus("a", "a", null),
            saves = listOf(save(1, "a"), save(2, "b")),
            states = mapOf(1 to SetStatus("s", "s", null)),
            newestStates = mapOf(1 to state(10, 1, "s")),
            anytime = true,
        )!!
        assertEquals(listOf(2L, 1L), offer.saves.map { it.id })
        assertEquals(listOf(false, true), offer.saves.map { it.onThor })
        assertEquals(1L, offer.preselectedSave)
        assertEquals(listOf(1), offer.states.map { it.slot })
        assertFalse(offer.statesChecked)
        assertTrue(offer.anytime)
    }

    @Test
    fun anytimeKeepsTheThorsSaveWhenRomMDoesNotHaveIt() {
        val offer = offer(SetStatus("x", "a", null), listOf(save(1, "a")), anytime = true)!!
        assertNull(offer.preselectedSave)
    }

    @Test
    fun anytimeWithNothingOnRomMIsNull() {
        assertNull(offer(SetStatus("a", "a", null), anytime = true))
    }

    private val remote = listOf(save(1, "a"), save(2, "b"))

    @Test
    fun pickingAnOlderVersionUploadsTheThorsUnsavedCopyFirst() {
        val plan = SavePicker.plan(save(1, "a"), "x", remote)
        assertTrue(plan.uploadLocalFirst)
        assertEquals(1L, plan.download?.id)
        assertEquals("x", plan.syncedAfter)
        assertNull(plan.declined)
    }

    @Test
    fun pickingAVersionRomMAlreadyHasSkipsTheUpload() {
        val plan = SavePicker.plan(save(1, "a"), "b", remote)
        assertFalse(plan.uploadLocalFirst)
        assertEquals(1L, plan.download?.id)
        assertEquals("b", plan.syncedAfter)
    }

    @Test
    fun choosingWhatTheThorHasDownloadsNothing() {
        val plan = SavePicker.plan(save(2, "b"), "b", remote)
        assertFalse(plan.uploadLocalFirst)
        assertNull(plan.download)
        assertEquals("b", plan.syncedAfter)
    }

    @Test
    fun keepingTheThorsCopyMakesItUploadOnExit() {
        val plan = SavePicker.plan(null, "x", remote)
        assertFalse(plan.uploadLocalFirst)
        assertNull(plan.download)
        assertEquals("b", plan.syncedAfter)
        assertNull(plan.declined)
    }

    @Test
    fun turningDownWithNothingOnTheThorDeclinesTheNewest() {
        val plan = SavePicker.plan(null, null, remote)
        assertNull(plan.download)
        assertNull(plan.syncedAfter)
        assertEquals("b", plan.declined)
    }

    @Test
    fun statesInSlotKeepsThatGamesSlotNewestFirst() {
        val states = listOf(
            state(1, 3, "a"), state(2, 4, "b"), state(3, 3, "c"), state(4, 3, "d", gameId = "GL7E64"),
        )
        assertEquals(listOf(3L, 1L), RemoteSelection.statesInSlot(states, "GKYE01", 3).map { it.id })
    }
}
