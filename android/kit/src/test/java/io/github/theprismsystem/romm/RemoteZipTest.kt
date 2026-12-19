// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm

import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertThrows
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import io.github.theprismsystem.romm.sync.RomMHttpException
import java.io.ByteArrayOutputStream
import java.io.File
import java.io.IOException
import java.io.InputStream
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.zip.CRC32
import java.util.zip.ZipEntry
import java.util.zip.ZipException
import java.util.zip.ZipOutputStream
import kotlin.random.Random

class RemoteZipTest {
    @get:Rule
    val temp = TemporaryFolder()

    private val text = "text ".repeat(20_000).toByteArray()
    private val noise = Random(1).nextBytes(300_000)

    private fun zip(comment: String? = null, write: ZipOutputStream.() -> Unit): ByteArray {
        val bytes = ByteArrayOutputStream()
        ZipOutputStream(bytes).use { if (comment != null) it.setComment(comment); it.write() }
        return bytes.toByteArray()
    }

    private fun ZipOutputStream.add(name: String, content: ByteArray, stored: Boolean = false) {
        putNextEntry(ZipEntry(name).apply {
            if (stored) {
                method = ZipEntry.STORED
                size = content.size.toLong()
                crc = CRC32().apply { update(content) }.value
            }
        })
        write(content)
        closeEntry()
    }

    /** A server that ends each connection after [dropAfter] bytes and counts what it sent. */
    private class Server(val bytes: ByteArray, val dropAfter: Int = Int.MAX_VALUE) {
        val openedAt = mutableListOf<Long>()
        var sent = 0L

        fun open(offset: Long): InputStream {
            openedAt += offset
            var left = dropAfter
            val content = bytes.inputStream(offset.toInt(), bytes.size - offset.toInt())
            return object : InputStream() {
                override fun read(): Int = ByteArray(1).let { if (read(it, 0, 1) < 0) -1 else it[0].toInt() and 0xff }
                override fun read(b: ByteArray, off: Int, len: Int): Int {
                    if (left == 0) throw IOException("connection reset")
                    val count = content.read(b, off, minOf(len, left))
                    if (count > 0) { left -= count; sent += count }
                    return count
                }
            }
        }
    }

    private fun remote(server: Server) = RemoteZip(server.bytes.size.toLong(), retryDelayMs = 0, open = server::open)

    private fun RemoteZip.extractAll(onProgress: (Long) -> Unit = {}): Map<String, ByteArray> {
        val targets = entries().filterNot { it.isDirectory }.associateWith { File(temp.root, it.name) }
        extract(targets, onProgress)
        return targets.entries.associate { (entry, file) -> entry.name to file.readBytes() }
    }

    @Test
    fun listsWhatIsInTheArchive() {
        val entries = remote(Server(zip(comment = "a comment") {
            putNextEntry(ZipEntry("Mod/"))
            add("Mod/romfs/text.txt", text)
            add("Mod/Änderungen.txt", noise, stored = true)
        })).entries()
        assertEquals(listOf("Mod/", "Mod/romfs/text.txt", "Mod/Änderungen.txt"), entries.map { it.name })
        assertEquals(listOf(0L, text.size.toLong(), noise.size.toLong()), entries.map { it.size })
        assertEquals(listOf(true, false, false), entries.map { it.isDirectory })
    }

    @Test
    fun unpacksCompressedAndStoredFiles() {
        val progress = mutableListOf<Long>()
        val files = remote(Server(zip {
            add("romfs/text.txt", text)
            add("romfs/noise.bin", noise)
            add("exefs/stored.bin", noise, stored = true)
            add("exefs/empty", ByteArray(0))
        })).extractAll { progress += it }
        assertArrayEquals(text, files["romfs/text.txt"])
        assertArrayEquals(noise, files["romfs/noise.bin"])
        assertArrayEquals(noise, files["exefs/stored.bin"])
        assertEquals(0, files["exefs/empty"]!!.size)
        assertEquals(progress.sorted(), progress)
        assertEquals(text.size + 2L * noise.size, progress.last())
    }

    @Test
    fun downloadsOnlyTheFilesItNeeds() {
        val big = Random(2).nextBytes(12_000_000)
        val server = Server(zip {
            add("first.txt", text)
            add("big.bin", big, stored = true)
            add("last.txt", text)
        })
        val zip = remote(server)
        val target = File(temp.root, "last.txt")
        zip.extract(mapOf(zip.entries().last() to target)) {}
        assertArrayEquals(text, target.readBytes())
        assertTrue("sent ${server.sent} bytes", server.sent < 1_000_000)
    }

    @Test
    fun continuesWhereADroppedConnectionStopped() {
        val server = Server(zip { add("noise.bin", noise); add("text.txt", text) }, dropAfter = 70_000)
        val files = remote(server).extractAll()
        assertArrayEquals(noise, files["noise.bin"])
        assertArrayEquals(text, files["text.txt"])
        assertTrue("sent ${server.sent} bytes", server.sent < 3L * server.bytes.size)
    }

    @Test
    fun givesUpWhenTheServerStaysAway() {
        val server = Server(zip { add("text.txt", text) }, dropAfter = 0)
        assertThrows(IOException::class.java) { remote(server).entries() }
        assertTrue(server.openedAt.size in 2..10)
    }

    @Test
    fun doesNotAskAgainForAFileTheServerRefuses() {
        var asked = 0
        val zip = RemoteZip(1000, retryDelayMs = 0) { asked++; throw RomMHttpException(404, "gone") }
        assertThrows(RomMHttpException::class.java) { zip.entries() }
        assertEquals(1, asked)
    }

    @Test
    fun noticesDamagedFiles() {
        val bytes = zip { add("stored.bin", noise, stored = true) }
        bytes[1000] = (bytes[1000] + 1).toByte()
        assertThrows(ZipException::class.java) { remote(Server(bytes)).extractAll() }
    }

    @Test
    fun readsArchivesWithMoreFilesThanTheClassicFormatCounts() {
        val server = Server(zip { repeat(70_000) { add("$it", ByteArray(0)) } })
        assertEquals(70_000, remote(server).entries().size)
    }

    @Test
    fun rejectsWhatIsNotAZip() {
        assertThrows(ZipException::class.java) { remote(Server(noise)).entries() }
        assertThrows(ZipException::class.java) { remote(Server(ByteArray(0))).entries() }
    }

    @Test
    fun aDamagedArchiveIsAnErrorAndNothingWorse() {
        val intact = zip { repeat(20) { add("file $it.txt", "content $it".toByteArray()) } }
        val random = Random(3)
        repeat(500) {
            val bytes = intact.copyOf()
            repeat(1 + random.nextInt(4)) { bytes[random.nextInt(bytes.size)] = random.nextInt().toByte() }
            try {
                val zip = remote(Server(bytes))
                zip.extract(zip.entries().associateWith { File(temp.root, "out") }) {}
            } catch (_: IOException) {
            }
        }
    }

    @Test
    fun impossibleValuesInALargeArchiveAreErrors() {
        val intact = zip { repeat(70_000) { add("$it", ByteArray(0)) } }
        val end = intact.size - 22
        val fields = mapOf("count" to end - 76 + 32, "index size" to end - 76 + 40, "index offset" to end - 76 + 48, "end record" to end - 20 + 8)
        for ((name, at) in fields) {
            for (value in listOf(-1L, Long.MAX_VALUE, 1L shl 40)) {
                val bytes = intact.copyOf()
                ByteBuffer.wrap(bytes).order(ByteOrder.LITTLE_ENDIAN).putLong(at, value)
                assertThrows("$name $value", ZipException::class.java) { remote(Server(bytes)).entries() }
            }
        }
    }

    @Test
    fun stopsWhenTheCallerThrows() {
        class Cancelled : RuntimeException()
        val zip = remote(Server(zip { add("a", noise); add("b", noise) }))
        assertThrows(Cancelled::class.java) { zip.extractAll { throw Cancelled() } }
        assertFalse(File(temp.root, "b").exists())
    }
}
