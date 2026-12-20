// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm

import org.junit.Assert.assertEquals
import org.junit.Test

class RomMGameNamesTest {
    private fun file(id: Long, name: String, romId: Long = id * 10, romName: String? = null) =
        RomMFile(id, romId, name, 1024, "nds", romName = romName)

    @Test
    fun hidesGamesThatAreOnTheDevice() {
        val catalog = listOf(file(1, "Kirby (USA).zip"), file(2, "Kirby (Europe).zip"))
        assertEquals(listOf(catalog[1]), RomMGameNames.remoteGames(listOf("kirby (usa).nds"), catalog))
        assertEquals(catalog, RomMGameNames.remoteGames(emptyList(), catalog))
    }

    @Test
    fun showsRomMsNames() {
        assertEquals(
            mapOf(1L to "Kirby Super Star Ultra", 2L to "Advance Wars", 3L to "(demo)"),
            RomMGameNames.names(listOf(
                file(1, "Kirby (USA).zip", romName = "Kirby Super Star Ultra"),
                file(2, "Advance Wars (USA) [!].nds", romName = " "),
                file(3, "(demo).nds"),
            )),
        )
    }

    @Test
    fun tellsTheFilesOfOneRomApart() {
        assertEquals(
            mapOf(1L to "Pokemon Platinum (USA)", 2L to "Pokemon Platinum Hack"),
            RomMGameNames.names(listOf(
                file(1, "Pokemon Platinum (USA).nds", romId = 7, romName = "Pokemon Platinum"),
                file(2, "Pokemon Platinum Hack.nds", romId = 7, romName = "Pokemon Platinum"),
            )),
        )
    }

    @Test
    fun linksGamesOnTheDeviceToTheirRom() {
        val catalog = listOf(
            file(2, "Tetris DS.zip", romId = 20),
            file(1, "Tetris DS.nds", romId = 10),
            file(3, "Other.nds", romId = 30),
        )
        assertEquals(
            mapOf("TETRIS DS" to RomMGameLink(10, 1, "Tetris DS.nds")),
            RomMGameNames.links(listOf("TETRIS DS.nds", "Unknown.nds"), catalog),
        )
    }
}
