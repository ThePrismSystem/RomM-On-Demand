// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm.sync

import io.github.theprismsystem.romm.RomMCredentials
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.jsonArray
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive
import kotlinx.serialization.json.long
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Assume.assumeTrue
import org.junit.Before
import org.junit.Test
import java.io.ByteArrayOutputStream
import java.io.DataInputStream
import java.net.HttpURLConnection
import java.net.URL
import java.nio.ByteBuffer
import java.util.Base64
import java.util.zip.CRC32
import java.util.zip.DeflaterOutputStream
import kotlin.random.Random

/**
 * Talks to a live RomM server: set ROMM_TEST_URL, ROMM_TEST_USER, ROMM_TEST_PASSWORD and
 * ROMM_TEST_ROM_ID (a GameCube ROM whose game ID is ROMM_TEST_GAME_ID). Skipped otherwise.
 * It uploads saves and states to that ROM.
 */
class RomMApiClientIntegrationTest {
    private lateinit var api: RomMApiClient
    private var romId = 0L
    private lateinit var gameId: String

    @Before
    fun setUp() {
        val url = System.getenv("ROMM_TEST_URL")
        val user = System.getenv("ROMM_TEST_USER")
        val password = System.getenv("ROMM_TEST_PASSWORD")
        assumeTrue(!url.isNullOrEmpty() && !user.isNullOrEmpty() && !password.isNullOrEmpty())
        api = RomMApiClient(RomMCredentials(url!!, user!!, password!!, allowHttp = true))
        romId = System.getenv("ROMM_TEST_ROM_ID")?.toLongOrNull() ?: 1L
        gameId = System.getenv("ROMM_TEST_GAME_ID") ?: "GTSE01"
    }

    @Test
    fun listsAndDownloadsTheCoverOfARom() {
        val url = System.getenv("ROMM_TEST_URL")!!.trimEnd('/')
        uploadCover(url, romId, solidPng(Random.nextInt(0xffffff)))

        val covers = api.listCovers(api.listPlatforms().map { it.id })
        val path = covers[romId]
        assertTrue("ROM $romId has no cover in $covers", path != null)
        val image = api.downloadCover(path!!)
        assertArrayEquals(PNG_SIGNATURE, image.copyOf(PNG_SIGNATURE.size))
    }

    @Test
    fun listsPlatformsWithTheirFolderNames() {
        val platforms = api.listPlatforms()
        assertTrue(platforms.isNotEmpty())
        assertTrue(platforms.all { it.slug.isNotBlank() && it.fsSlug.isNotBlank() })
    }

    @Test
    fun downloadsAFileFromAnyOffset() {
        val file = listFiles(romId).first { it.sizeBytes > 1000 }
        val start = api.openFile(file.id, file.name, 0).use { input -> ByteArray(1000).also { DataInputStream(input).readFully(it) } }
        val later = api.openFile(file.id, file.name, 600).use { input -> ByteArray(400).also { DataInputStream(input).readFully(it) } }
        assertArrayEquals(start.copyOfRange(600, 1000), later)
        val end = api.openFile(file.id, file.name, file.sizeBytes - 10).use { it.readBytes() }
        assertEquals(10, end.size)
        val missing = runCatching { api.openFile(999_999, "missing.zip", 0) }.exceptionOrNull()
        assertTrue("$missing", missing is RomMHttpException && missing.code == 404)
    }

    private class ServerFile(val id: Long, val name: String, val sizeBytes: Long)

    private fun listFiles(romId: Long): List<ServerFile> {
        val request = URL(System.getenv("ROMM_TEST_URL")!!.trimEnd('/') + "/api/roms/$romId").openConnection()
        val login = "${System.getenv("ROMM_TEST_USER")}:${System.getenv("ROMM_TEST_PASSWORD")}"
        request.setRequestProperty("Authorization", "Basic " + Base64.getEncoder().encodeToString(login.toByteArray()))
        val rom = Json.parseToJsonElement(request.getInputStream().use { String(it.readBytes()) }).jsonObject
        return rom.getValue("files").jsonArray.map { it.jsonObject }.map {
            ServerFile(it.getValue("id").jsonPrimitive.long, it.getValue("file_name").jsonPrimitive.content, it.getValue("file_size_bytes").jsonPrimitive.long)
        }
    }

    @Test
    fun saveSetRoundTripsWithMatchingHashes() {
        val unique = System.nanoTime().toString()
        val entries = listOf(
            ArchiveEntry("GC/USA/Card A/01-${gameId.take(4)}-a.gci", (gameId + unique).toByteArray()),
            ArchiveEntry("GC/USA/Card A/01-${gameId.take(4)}-b.gci", "second $unique".toByteArray()),
        )
        val localHash = RomMHash.zipContents(entries)

        val archive = SaveArchive.write(entries)
        val uploaded = api.uploadSave(romId, "Integration.saves.zip", archive)
        assertEquals(localHash, uploaded.contentHash)

        val newest = RemoteSelection.savesNewestFirst(api.listSaves(romId)).firstOrNull()
        assertEquals(uploaded.id, newest?.id)
        assertEquals(localHash, newest?.contentHash)
        assertEquals(archive.size.toLong(), newest?.sizeBytes)

        val downloaded = SaveArchive.read(api.downloadSave(newest!!.id))
        assertEquals(localHash, RomMHash.zipContents(downloaded))
    }

    @Test
    fun stateRoundTripsAndReplacesItsSlot() {
        val first = "state one ${System.nanoTime()}".toByteArray()
        val second = "state two ${System.nanoTime()}".toByteArray()
        val name = "$gameId.s07"

        api.uploadState(romId, name, first)
        val replaced = api.uploadState(romId, name, second)
        assertEquals(RomMHash.file(second), replaced.contentHash)

        val slot = RemoteSelection.newestStatesBySlot(api.listStates(romId), gameId)[7]
        assertEquals(replaced.id, slot?.id)
        assertArrayEquals(second, api.downloadState(slot!!.id))
    }

    private fun uploadCover(url: String, romId: Long, png: ByteArray) {
        val boundary = "cover-${System.nanoTime()}"
        val body = ("--$boundary\r\nContent-Disposition: form-data; name=\"artwork\"; filename=\"cover.png\"\r\n" +
            "Content-Type: image/png\r\n\r\n").toByteArray() + png + "\r\n--$boundary--\r\n".toByteArray()
        val connection = URL("$url/api/roms/$romId").openConnection() as HttpURLConnection
        connection.requestMethod = "PUT"
        connection.doOutput = true
        connection.setRequestProperty("Authorization", "Basic " + Base64.getEncoder().encodeToString(
            "${System.getenv("ROMM_TEST_USER")}:${System.getenv("ROMM_TEST_PASSWORD")}".toByteArray()))
        connection.setRequestProperty("Content-Type", "multipart/form-data; boundary=$boundary")
        connection.outputStream.use { it.write(body) }
        assertEquals(200, connection.responseCode)
        connection.disconnect()
    }

    /** A small PNG filled with [rgb], so each run uploads a different image. */
    private fun solidPng(rgb: Int): ByteArray {
        val width = 8
        val height = 8
        val row = byteArrayOf(0) + ByteArray(width * 3) { i -> (rgb shr (16 - 8 * (i % 3))).toByte() }
        val pixels = (0 until height).fold(ByteArray(0)) { all, _ -> all + row }
        fun chunk(type: String, data: ByteArray): ByteArray {
            val crc = CRC32().apply { update(type.toByteArray()); update(data) }.value
            return ByteBuffer.allocate(4).putInt(data.size).array() + type.toByteArray() + data +
                ByteBuffer.allocate(4).putInt(crc.toInt()).array()
        }
        val header = ByteBuffer.allocate(13).putInt(width).putInt(height)
            .put(byteArrayOf(8, 2, 0, 0, 0)).array()
        val compressed = ByteArrayOutputStream().also { out ->
            DeflaterOutputStream(out).use { it.write(pixels) }
        }.toByteArray()
        return PNG_SIGNATURE + chunk("IHDR", header) + chunk("IDAT", compressed) + chunk("IEND", ByteArray(0))
    }

    private companion object {
        val PNG_SIGNATURE = byteArrayOf(0x89.toByte(), 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A)
    }
}
