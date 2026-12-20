// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm

import org.junit.Assert.assertEquals
import org.junit.Test

class RomMFileAddressTest {
    private fun of(vararg segments: String) = RomMFileAddress.of(segments.toList())

    @Test
    fun aGameHasItsFileId() {
        assertEquals(RomMFileAddress.Game(33), of("33", "Meme Run (US).wua"))
        assertEquals(RomMFileAddress.Game(33), of("33"))
    }

    @Test
    fun theFolderOfAllGamesIsADocumentTree() {
        assertEquals(RomMFileAddress.Folder, of("tree", "games"))
        assertEquals(RomMFileAddress.Folder, of("tree", "games", "document", "games"))
        assertEquals(RomMFileAddress.Children, of("tree", "games", "document", "games", "children"))
    }

    @Test
    fun aGameInTheFolderHasItsDocumentId() {
        assertEquals(RomMFileAddress.Game(33), of("tree", "games", "document", "33/Meme Run (US).wua"))
        assertEquals(RomMFileAddress.Game(33), of("document", "33/Meme Run (US).wua"))
    }

    @Test
    fun anythingElseIsUnknown() {
        for (segments in listOf(
            arrayOf(), arrayOf("x", "a.iso"), arrayOf("tree"), arrayOf("tree", "games", "document"),
            arrayOf("tree", "games", "document", "other"), arrayOf("tree", "games", "document", "33/a.iso", "children"),
        )) {
            assertEquals(segments.joinToString("/"), null, of(*segments))
        }
    }
}
