// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm.sync

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import java.io.File

class SyncStateStoreTest {
    @get:Rule
    val temp = TemporaryFolder()

    private val warnings = mutableListOf<String>()
    private fun store(file: File) = SyncStateStore({ file }) { warnings += it }
    private fun target(key: String, romId: Long = 7) = SaveTarget(key, romId, "Title", "Base")

    @Test
    fun remembersWhatWasSyncedAndWhatWaits() {
        val file = File(temp.root, "RomM/sync-state.json")
        store(file).update { it.copy(synced = mapOf("k" to "h"), pending = listOf(target("GALE01"))) }
        assertEquals("h", store(file).read().synced["k"])
        assertEquals(listOf(target("GALE01")), store(file).read().pending)
    }

    @Test
    fun gamesWithTheSameKeyWaitForTheirOwnUpload() {
        val store = store(File(temp.root, "sync-state.json"))
        store.markPending(target("GXXE01", romId = 1))
        store.markPending(target("GXXE01", romId = 2))
        store.markPending(target("GXXE01", romId = 2))
        assertEquals(listOf(1L, 2L), store.read().pending.map { it.romId })
        store.clearPending(target("GXXE01", romId = 2))
        assertEquals(listOf(1L), store.read().pending.map { it.romId })
    }

    @Test
    fun aStateThatCannotBeSavedIsReportedAndNeverThrows() {
        val blocked = File(temp.newFile("not-a-folder"), "sync-state.json")
        store(blocked).update { it.copy(synced = mapOf("k" to "h")) }
        assertEquals(1, warnings.size)
        assertNull(store(blocked).read().synced["k"])
    }

    @Test
    fun eachVersionOfAGameKeepsItsOwnRecord() {
        val store = store(File(temp.root, "sync-state.json"))
        // Written before versions were told apart.
        store.update { it.copy(synced = mapOf("7|saves" to "old"), declined = mapOf("7|saves" to "no")) }
        assertEquals("old", store.synced(SyncStateStore.savesKey(target("GALE01"))))
        assertEquals("no", store.declined(SyncStateStore.savesKey(target("GALE01"))))

        store.update { it.copy(synced = it.synced + (SyncStateStore.savesKey(target("GALE01")) to "usa")) }
        assertEquals("usa", store.synced(SyncStateStore.savesKey(target("GALE01"))))
        assertEquals("old", store.synced(SyncStateStore.savesKey(target("GALP01"))))
    }
}
