// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.nio.file.Files

class RomMPathsTest {
    @Test
    fun buildsAndParsesPaths() {
        val path = RomMPaths.build(42, "Wind Waker (USA).rvz")
        assertEquals("romm://42/Wind Waker (USA).rvz", path)
        assertTrue(RomMPaths.isRomMPath(path))
        assertEquals(42L, RomMPaths.fileId(path))
    }

    @Test
    fun rejectsMalformedPaths() {
        assertFalse(RomMPaths.isRomMPath("/sdcard/Games/game.iso"))
        assertNull(RomMPaths.fileId("/sdcard/Games/game.iso"))
        assertNull(RomMPaths.fileId("romm:///game.iso"))
        assertNull(RomMPaths.fileId("romm://12a/game.iso"))
        assertNull(RomMPaths.fileId("romm://-3/game.iso"))
    }

    @Test
    fun matchesExtensionsWithoutCase() {
        val switch = setOf("nsp", "xci", "nsz", "xcz")
        for (name in listOf("a.nsp", "a.XCI", "Game [0100000000010000].nsz", "a.xcz")) {
            assertTrue(name, RomMPaths.hasExtension(name, switch))
        }
        for (name in listOf("a.nca", "manual.pdf", "noext", "a.nsp.txt")) {
            assertFalse(name, RomMPaths.hasExtension(name, switch))
        }
    }

    @Test
    fun keepsFileNamesUsableAsPathSegments() {
        assertEquals("romm://7/a_b.iso", RomMPaths.build(7, "a/b.iso"))
    }
}

class RomMCatalogTest {
    private val listing = """
        [
          {"file_id": 11, "rom_id": 5, "filename": "Melee.rvz", "size_bytes": 1459978240,
           "platform_slug": "ngc", "virtual_path": "/ngc/Melee.rvz", "md5_hash": null,
           "rom_name": "Super Smash Bros. Melee"},
          {"file_id": 12, "rom_id": 6, "filename": "Manual.pdf", "size_bytes": 1000,
           "platform_slug": "ngc"},
          {"file_id": 13, "rom_id": 7, "filename": "Galaxy.wbfs", "size_bytes": 4699979776,
           "platform_slug": "wii", "category": null},
          {"file_id": 14, "rom_id": 7, "filename": "Galaxy Update.wbfs", "size_bytes": 100,
           "platform_slug": "wii", "category": "update"}
        ]
    """.trimIndent()

    @Test
    fun parsesTheEngineListingAndKeepsPlayableFiles() {
        val files = RomMCatalog.playable(RomMCatalog.parse(listing)) {
            RomMPaths.hasExtension(it, setOf("rvz", "wbfs"))
        }
        assertEquals(listOf(11L, 13L, 14L), files.map { it.fileId })
        assertEquals(5L, files[0].romId)
        assertEquals("Super Smash Bros. Melee", files[0].romName)
        assertEquals(null, files[1].romName)
        assertEquals(4699979776L, files[1].sizeBytes)
        assertEquals("romm://13/Galaxy.wbfs", files[1].path)
        assertEquals(null, files[1].category)
        assertEquals("update", files[2].category)
    }

    @Test
    fun gamesLeaveOutUpdatesDlcAndUnsupportedFiles() {
        val files = RomMCatalog.parse(listing) + RomMFile(15, 7, "Galaxy DLC.wbfs", 1, "wii", category = "dlc") +
            RomMFile(16, 7, "Galaxy Alt.wbfs", 1, "wii", category = "game")
        val games = RomMCatalog.games(files) { RomMPaths.hasExtension(it, setOf("rvz", "wbfs")) }
        assertEquals(listOf(11L, 13L, 16L), games.map { it.fileId })
    }

    @Test
    fun gamesKeepHacksDemosAndOtherStandaloneVersions() {
        val files = listOf("hack", "demo", "translation", "prototype").mapIndexed { i, category ->
            RomMFile(20L + i, 7, "Galaxy $category.wbfs", 1, "wii", category = category)
        }
        val games = RomMCatalog.games(files) { RomMPaths.hasExtension(it, setOf("wbfs")) }
        assertEquals(listOf(20L, 21L, 22L, 23L), games.map { it.fileId })
    }

    @Test
    fun roundTripsThroughItsStoredForm() {
        val files = RomMCatalog.parse(listing)
        assertEquals(files, RomMCatalog.parse(RomMCatalog.encode(files)))
    }
}

class RomMGameListTest {
    private data class GameInfo(val path: String, val gameId: String, val revision: Int, val discNumber: Int)

    private fun game(path: String, id: String, revision: Int = 0, disc: Int = 0) =
        GameInfo(path, id, revision, disc)

    private fun key(game: GameInfo) =
        if (game.gameId.isEmpty()) null else Triple(game.gameId, game.revision, game.discNumber)

    private val firstDiscThenNewest = compareBy<GameInfo> { it.discNumber }.thenByDescending { it.revision }

    @Test
    fun hidesRomMCopiesOfGamesThatAreOnTheDevice() {
        val local = game("/sdcard/Melee.iso", "GALE01")
        val remote = game("romm://1/Melee.rvz", "GALE01")
        val otherRegion = game("romm://2/Melee (Europe).rvz", "GALP01")
        val otherRevision = game("romm://3/Melee (Rev 2).rvz", "GALE01", revision = 2)
        val disc2 = game("romm://4/Game (Disc 2).rvz", "GXXE01", disc = 1)
        val localDisc1 = game("/sdcard/Game (Disc 1).iso", "GXXE01", disc = 0)

        val all = listOf(local, remote, otherRegion, otherRevision, disc2, localDisc1)
        val shown = RomMGameList.hideRemoteDuplicates(all, emptyMap(), { it.path }, ::key)

        assertEquals(listOf(local, otherRegion, otherRevision, disc2, localDisc1), shown)
    }

    @Test
    fun aLocalGameHidesOnlyItsOwnCopyOfGamesWithTheSameKey() {
        val local = game("/sdcard/Pokemon XD (USA).iso", "GXXE01")
        val original = game("romm://7/Pokemon XD - Gale of Darkness (US).rvz", "GXXE01")
        val hack = game("romm://5/Pokemon XG - Next Gen (Hack) (v1.2.1).iso", "GXXE01")
        val all = listOf(local, original, hack)
        assertEquals(listOf(local, hack), RomMGameList.hideRemoteDuplicates(all, emptyMap(), { it.path }, ::key))

        val localHack = game("content://games/document/primary%3APokemon%20XG.iso", "GXXE01")
        assertEquals(listOf(localHack, original), RomMGameList.hideRemoteDuplicates(listOf(localHack, original, hack), emptyMap(), { it.path }, ::key))
    }

    @Test
    fun aLocalGameHidesEveryCopyThatItsRomHas() {
        val local = game("/sdcard/Melee.iso", "GALE01")
        val iso = game("romm://1/Melee.iso", "GALE01")
        val rvz = game("romm://2/Super Smash Bros. Melee.rvz", "GALE01")
        val hack = game("romm://3/Melee Akaneia.iso", "GALE01")
        val romOfFile = mapOf(1L to 10L, 2L to 10L, 3L to 30L)
        assertEquals(listOf(local, hack), RomMGameList.hideRemoteDuplicates(listOf(local, iso, rvz, hack), romOfFile, { it.path }, ::key))
    }

    @Test
    fun aLocalGameBelongsToTheRomWithTheMostSimilarName() {
        val romOfFile = mapOf(7L to 70L, 5L to 50L, 8L to 80L)
        val xd = game("/sdcard/Pokemon XD (USA).iso", "GXXE01")
        val xg = game("/sdcard/Pokemon XG.iso", "GXXE01")
        val melee = game("/sdcard/Melee.iso", "GALE01")
        val games = listOf(
            xd, xg, melee,
            game("romm://7/Pokemon XD - Gale of Darkness (US).rvz", "GXXE01"),
            game("romm://5/Pokemon XG - Next Gen (Hack) (v1.2.1).iso", "GXXE01"),
            game("romm://8/Super Smash Bros. Melee.rvz", "GALE01"),
        )
        val links = RomMGameList.linksOfLocalGames(games, romOfFile, { it.path }, ::key)
        assertEquals(mapOf(xd.path to 70L, xg.path to 50L), links.mapValues { it.value.romId }) // Melee's key is enough
    }

    @Test
    fun leavesGamesWithoutAKeyAlone() {
        val a = game("/sdcard/homebrew.iso", "")
        val b = game("romm://9/homebrew.iso", "")
        assertEquals(listOf(a, b), RomMGameList.hideRemoteDuplicates(listOf(a, b), emptyMap(), { it.path }, ::key))
    }

    @Test
    fun hidesARemoteSwitchGameWhoseTitleIdMatchesALocalOne() {
        val local = "content://games/Odyssey.nsp" to "0100000000010000"
        val remote = "romm://5/Odyssey [0100000000010000].nsp" to "0100000000010000"
        val unknown = "romm://6/Mystery.nsp" to ""
        val shown = RomMGameList.hideRemoteDuplicates(
            listOf(local, remote, unknown), emptyMap(), { it.first }, { it.second.ifEmpty { null } }
        )
        assertEquals(listOf(local, unknown), shown)
    }

    @Test
    fun mapsGameIdsToTheRomOfTheFirstDisc() {
        val romOfFile = mapOf(1L to 100L, 2L to 200L, 3L to 300L, 4L to 400L)
        val games = listOf(
            game("/sdcard/Melee.iso", "GALE01"),
            game("romm://2/Game (Disc 2).rvz", "GXXE01", disc = 1),
            game("romm://1/Game (Disc 1).rvz", "GXXE01", disc = 0),
            game("romm://3/Melee.rvz", "GALE01"),
            game("romm://4/Melee (Rev 1).rvz", "GALE01", revision = 1),
            game("romm://99/Unknown.rvz", "GUNK01"),
        )

        val map = RomMGameList.linksByKey(games, romOfFile, { it.path }, { it.gameId.ifEmpty { null } }, firstDiscThenNewest)

        assertEquals(100L, map["GXXE01"]?.romId)
        assertEquals(1L, map["GXXE01"]?.fileId)
        assertEquals("Game (Disc 1).rvz", map["GXXE01"]?.fileName)
        assertEquals(400L, map["GALE01"]?.romId)
        assertNull(map["GUNK01"])
    }
}

class RomMServerTest {
    @Test
    fun probesTheAddressAsTypedSoABareHostCanFallBackToHttp() {
        assertEquals("10.0.2.2:18080", RomMServer.probeTarget(" 10.0.2.2:18080/ "))
        assertEquals("https://romm.example", RomMServer.probeTarget("https://romm.example/"))
    }

    @Test
    fun signsInOverHttpsForABareHostThatAnswersOverHttps() {
        assertEquals(
            RomMServer.Step.SignIn("https://romm.example"),
            RomMServer.nextStep("romm.example", RomMNative.PROTOCOL_HTTPS_AVAILABLE)
        )
    }

    @Test
    fun signsInOverHttpsEvenWhenTheUserTypedHttp() {
        assertEquals(
            RomMServer.Step.SignIn("https://romm.example:8080"),
            RomMServer.nextStep("http://romm.example:8080/", RomMNative.PROTOCOL_HTTPS_AVAILABLE)
        )
    }

    @Test
    fun asksBeforeUsingHttpForABareHost() {
        assertEquals(
            RomMServer.Step.AskHttp("http://10.0.2.2:18080"),
            RomMServer.nextStep("10.0.2.2:18080", RomMNative.PROTOCOL_HTTP_APPROVAL_REQUIRED)
        )
    }

    @Test
    fun reportsCertificateAndUnreachableFailures() {
        assertEquals(
            RomMServer.Step.CertificateFailure,
            RomMServer.nextStep("romm.example", RomMNative.PROTOCOL_CERTIFICATE_FAILURE)
        )
        assertEquals(
            RomMServer.Step.Unreachable,
            RomMServer.nextStep("romm.example", RomMNative.PROTOCOL_UNAVAILABLE)
        )
        assertEquals(RomMServer.Step.Unreachable, RomMServer.nextStep("romm.example", -7))
    }
}

class ScanCounterTest {
    private val tabs = mapOf("gc" to "gamecube", "wii" to "wii")

    private fun file(id: Long, folder: String = "gc") =
        RomMFile(fileId = id, romId = id, filename = "game$id.rvz", sizeBytes = 1, platformSlug = folder)

    @Test
    fun onlyGamesMissingFromTheCacheNeedReading() {
        val catalog = listOf(file(1), file(2), file(3))
        val counter = ScanCounter.forScan(catalog, cachedPaths = setOf(file(2).path, "/sdcard/local.iso"), tabs)
        assertEquals(ScanProgress(0, 2), counter.record(longArrayOf()).overall)
    }

    @Test
    fun countsEachGameToReadOnceAcrossPolls() {
        val counter = ScanCounter.forScan(listOf(file(1), file(2), file(3)), cachedPaths = emptySet(), tabs)
        assertEquals(ScanProgress(1, 3), counter.record(longArrayOf(1, 1)).overall)
        assertEquals(ScanProgress(2, 3), counter.record(longArrayOf(1, 3, 99)).overall)
    }

    @Test
    fun nothingToReadWhenEveryGameIsCached() {
        val catalog = listOf(file(1))
        assertEquals(0, ScanCounter.forScan(catalog, setOf(file(1).path), tabs).total)
    }

    @Test
    fun splitsProgressByTheTabEachGameShowsIn() {
        val catalog = listOf(file(1), file(2), file(3, "wii"), file(4, "wii"))
        val counter = ScanCounter.forScan(catalog, cachedPaths = setOf(file(3, "wii").path), tabs)
        assertEquals(
            mapOf("gamecube" to ScanProgress(1, 2), "wii" to ScanProgress(1, 1)),
            counter.record(longArrayOf(2, 4)).byTab
        )
    }

    @Test
    fun aTabWithNothingToReadHasNoProgress() {
        val catalog = listOf(file(1), file(2, "wii"))
        val counter = ScanCounter.forScan(catalog, cachedPaths = setOf(file(2, "wii").path), tabs)
        assertEquals(setOf("gamecube"), counter.record(longArrayOf()).byTab.keys)
    }

    @Test
    fun gamesFromAnUnknownFolderCountOnlyOverall() {
        val counter = ScanCounter.forScan(listOf(file(1, "other")), cachedPaths = emptySet(), tabs)
        val scan = counter.record(longArrayOf(1))
        assertEquals(ScanProgress(1, 1), scan.overall)
        assertTrue(scan.byTab.isEmpty())
    }
}

class RomMPlatformsTest {
    @Test
    fun mapsEachFolderToTheTabOfItsRomMPlatform() {
        val platforms = listOf(
            RemotePlatform(slug = "ngc", fsSlug = "gc"),
            RemotePlatform(slug = "wii", fsSlug = "wii"),
            RemotePlatform(slug = "nes", fsSlug = "nes"),
        )
        assertEquals(
            mapOf("gc" to "gamecube", "wii" to "wii"),
            RomMPlatforms.tabsByFolder(platforms, mapOf("ngc" to "gamecube", "wii" to "wii"))
        )
    }

    @Test
    fun listsTheIdsOfGameCubeAndWiiPlatforms() {
        val platforms = listOf(
            RemotePlatform(slug = "ngc", fsSlug = "gc", id = 7),
            RemotePlatform(slug = "nes", fsSlug = "nes", id = 8),
            RemotePlatform(slug = "wii", fsSlug = "wii", id = 9),
        )
        assertEquals(listOf(7L, 9L), RomMPlatforms.libraryPlatformIds(platforms, setOf("ngc", "wii")))
    }
}

class LibraryStepsTest {
    private val done = LibrarySteps.State.DONE
    private val active = LibrarySteps.State.ACTIVE
    private val failed = LibrarySteps.State.FAILED

    @Test
    fun signingIn() {
        assertEquals(
            listOf(LibrarySteps.Step(active, LibrarySteps.Kind.SIGNING_IN)),
            LibrarySteps.of(RomMStatus.SigningIn, scan = null)
        )
    }

    @Test
    fun downloadingTheLibraryList() {
        assertEquals(
            listOf(
                LibrarySteps.Step(done, LibrarySteps.Kind.SIGNED_IN),
                LibrarySteps.Step(active, LibrarySteps.Kind.DOWNLOADING),
            ),
            LibrarySteps.of(RomMStatus.DownloadingList, scan = null)
        )
    }

    @Test
    fun readingGameDetailsThenReady() {
        val found = LibrarySteps.Step(done, LibrarySteps.Kind.FOUND, count = 412)
        assertEquals(
            listOf(
                LibrarySteps.Step(done, LibrarySteps.Kind.SIGNED_IN),
                found,
                LibrarySteps.Step(active, LibrarySteps.Kind.READING, count = 37, total = 412),
            ),
            LibrarySteps.of(RomMStatus.Connected(412), ScanProgress(37, 412))
        )
        assertEquals(
            listOf(LibrarySteps.Step(done, LibrarySteps.Kind.SIGNED_IN), found, LibrarySteps.Step(done, LibrarySteps.Kind.READY)),
            LibrarySteps.of(RomMStatus.Connected(412), scan = null)
        )
    }

    @Test
    fun failures() {
        assertEquals(
            listOf(LibrarySteps.Step(failed, LibrarySteps.Kind.FAILED, message = "bad password")),
            LibrarySteps.of(RomMStatus.Failed("bad password", signInRejected = true), scan = null)
        )
        assertEquals(
            listOf(
                LibrarySteps.Step(done, LibrarySteps.Kind.SIGNED_IN),
                LibrarySteps.Step(failed, LibrarySteps.Kind.FAILED, message = "timeout"),
            ),
            LibrarySteps.of(RomMStatus.Failed("timeout", signInRejected = false), scan = null)
        )
        assertEquals(emptyList<LibrarySteps.Step>(), LibrarySteps.of(RomMStatus.NotConfigured, scan = null))
    }
}

class CatalogAgeTest {
    private val day = 24 * 60 * 60 * 1000L

    @Test
    fun aCatalogNeverSyncedByTheAppIsStale() {
        assertTrue(CatalogAge.isStale(lastSyncMs = 0, nowMs = 5 * day))
    }

    @Test
    fun aCatalogIsFreshForADay() {
        assertFalse(CatalogAge.isStale(lastSyncMs = 5 * day, nowMs = 6 * day - 1))
        assertTrue(CatalogAge.isStale(lastSyncMs = 5 * day, nowMs = 6 * day))
    }

    @Test
    fun aClockThatWentBackwardsCountsAsStale() {
        assertTrue(CatalogAge.isStale(lastSyncMs = 5 * day, nowMs = 4 * day))
    }
}

class RomMCoverPathsTest {
    @Test
    fun listsCoversOnceThePlatformsAreKnown() {
        assertTrue(RomMCoverPaths.shouldList(listOf(7), relist = true, hasIndex = true))
        assertTrue(RomMCoverPaths.shouldList(listOf(7), relist = false, hasIndex = false))
        assertFalse(RomMCoverPaths.shouldList(listOf(7), relist = false, hasIndex = true))
        assertFalse(RomMCoverPaths.shouldList(emptyList(), relist = true, hasIndex = true))
        assertFalse(RomMCoverPaths.shouldList(emptyList(), relist = false, hasIndex = false))
    }

    private val big = "/assets/romm/resources/roms/2/2/cover/big.png?ts=2026-12-17 17:43:33"

    @Test
    fun everyGameCanDownloadItsCover() {
        val directory = Files.createTempDirectory("covers").toFile()
        try {
            val partials = listOf(1L, 1L, 42L, 43_121L).map { RomMCoverPaths.partialFile(directory, it) }
            assertEquals(4, partials.distinct().size)
            assertTrue(partials.all { it.isFile && it.parentFile == directory })
        } finally {
            directory.deleteRecursively()
        }
    }

    @Test
    fun encodesTheSpaceInTheTimestamp() {
        assertEquals(
            "/assets/romm/resources/roms/2/2/cover/big.png?ts=2026-12-17%2017:43:33",
            RomMCoverPaths.encode(big)
        )
    }

    @Test
    fun encodesOtherCharactersAsUtf8() {
        assertEquals("/covers/Pok%C3%A9mon%23.png", RomMCoverPaths.encode("/covers/Pokémon#.png"))
    }

    @Test
    fun aChangedCoverGetsANewFileName() {
        val updated = big.replace("17:43:33", "18:00:00")
        assertEquals(RomMCoverPaths.fileName(2, big), RomMCoverPaths.fileName(2, big))
        assertFalse(RomMCoverPaths.fileName(2, big) == RomMCoverPaths.fileName(2, updated))
        assertFalse(RomMCoverPaths.fileName(2, big) == RomMCoverPaths.fileName(3, big))
    }

    @Test
    fun usesTheSmallCoverAndKeepsOnlyRomsWithOne() {
        val page = """{"items":[{"id":2,"path_cover_large":"/big.png","path_cover_small":"/small.png"},
            {"id":3,"path_cover_small":""},{"id":4,"path_cover_small":null},{"id":5}],"total":4}"""
        assertEquals(mapOf(2L to "/small.png"), RomMCoverPaths.coversOnPage(page).covers)
        assertEquals(4, RomMCoverPaths.coversOnPage(page).total)
    }

    @Test
    fun aSingleRomsCoverIsTheLargeOneIfItHasOne() {
        assertEquals("/big.png", RomMCoverPaths.coverOfRom("""{"id":2,"path_cover_large":"/big.png","path_cover_small":"/small.png"}"""))
        assertEquals("/small.png", RomMCoverPaths.coverOfRom("""{"id":2,"path_cover_large":"","path_cover_small":"/small.png"}"""))
        assertEquals(null, RomMCoverPaths.coverOfRom("""{"id":2,"path_cover_large":null}"""))
    }

    @Test
    fun filesOfCoversNoLongerListedAreStale() {
        val covers = mapOf(2L to big)
        val current = RomMCoverPaths.fileName(2, big)
        assertEquals(setOf("2-old.img"), RomMCoverPaths.stale(setOf(current, "2-old.img"), covers))
    }
}

class LoadWhenReadyTest {
    private var ready = false
    private var loads = 0
    private val library = LoadWhenReady({ ready }) { loads++ }

    @Test
    fun loadsNothingBeforeItIsReady() {
        library.ensure()
        assertEquals(0, loads)
    }

    @Test
    fun aCallBeforeItIsReadyDoesNotCountAsLoaded() {
        library.ensure()
        ready = true
        library.ensure()
        assertEquals(1, loads)
    }

    @Test
    fun loadsOnlyOnce() {
        ready = true
        library.ensure()
        library.ensure()
        assertEquals(1, loads)
    }
}
