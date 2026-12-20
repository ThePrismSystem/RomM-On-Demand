// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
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

    /** A game keeps its address when it is renamed in RomM. */
    @Test
    fun anAddressFitsAGameWhateverItsName() {
        val game = RomMFile(33, 330, "Odin Sphere (USA).chd", 1, "ps2", "game", null)
        for (name in listOf("Odin Sphere (USA).chd", "Odin Sphere.CHD", "33")) assertTrue(name, RomMFileAddress.fits(game, name))
    }

    /** NetherSX2 asks for a .sym next to a game, which must not give it the game. */
    @Test
    fun anAddressWithAnotherEndingIsAnotherFile() {
        val game = RomMFile(33, 330, "Odin Sphere (USA).chd", 1, "ps2", "game", null)
        for (name in listOf("Odin Sphere (USA).sym", "Odin Sphere (USA)")) assertFalse(name, RomMFileAddress.fits(game, name))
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
