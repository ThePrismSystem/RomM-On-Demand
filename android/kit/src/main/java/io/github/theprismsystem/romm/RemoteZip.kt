// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm

import io.github.theprismsystem.romm.sync.RomMHttpException
import java.io.ByteArrayInputStream
import java.io.EOFException
import java.io.File
import java.io.IOException
import java.io.InputStream
import java.io.SequenceInputStream
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.zip.CRC32
import java.util.zip.Inflater
import java.util.zip.InflaterInputStream
import java.util.zip.ZipException

/**
 * A ZIP archive on a server, unpacked while it downloads. Its index is at the end and is read first,
 * so names and sizes are known before anything is written. [open] starts a download at an offset.
 */
class RemoteZip(
    private val size: Long,
    private val retryDelayMs: Long = RETRY_DELAY_MS,
    private val open: (offset: Long) -> InputStream,
) {
    class Entry internal constructor(
        val name: String,
        val size: Long,
        internal val compressedSize: Long,
        internal val method: Int,
        internal val crc: Long,
        internal val headerOffset: Long,
    ) {
        val isDirectory: Boolean get() = name.endsWith('/')
    }

    /** What the archive contains, in the order of its index. */
    fun entries(): List<Entry> = Download().use { download ->
        val tailStart = maxOf(0, size - MAX_TAIL)
        download.moveTo(tailStart)
        val tail = download.readBytes((size - tailStart).toInt())
        val end = (tail.capacity() - END_SIZE downTo 0).firstOrNull { tail.getInt(it) == END_SIGNATURE }
            ?: throw ZipException("Not a ZIP archive")
        var count = tail.u16(end + 10).toLong()
        var indexSize = tail.u32(end + 12)
        var indexOffset = tail.u32(end + 16)

        // An archive that is too large for these fields has a second set of them.
        val locator = end - LOCATOR_SIZE
        if (locator >= 0 && tail.getInt(locator) == LOCATOR_SIGNATURE) {
            download.moveTo(tail.getLong(locator + 8))
            val large = download.readBytes(LARGE_END_SIZE)
            if (large.getInt(0) != LARGE_END_SIGNATURE) throw ZipException("The archive's index is damaged")
            count = large.getLong(32)
            indexSize = large.getLong(40)
            indexOffset = large.getLong(48)
        }
        if (indexSize !in 0..MAX_INDEX || count !in 0..indexSize / INDEX_ENTRY_SIZE) {
            throw ZipException("The archive's index is damaged")
        }
        download.moveTo(indexOffset)
        val index = download.readBytes(indexSize.toInt())
        List(count.toInt()) { readEntry(index) }
    }

    /**
     * Unpacks entries of [entries] to files, in one download. [onProgress] gets the number of bytes
     * written so far, and can throw to stop.
     */
    fun extract(targets: Map<Entry, File>, onProgress: (written: Long) -> Unit) {
        val inflater = Inflater(true)
        val buffer = ByteArray(BUFFER_SIZE)
        var written = 0L
        try {
            Download().use { download ->
                for ((entry, file) in targets.entries.sortedBy { it.key.headerOffset }) {
                    val start = written
                    val crc = CRC32()
                    file.parentFile?.mkdirs()
                    file.outputStream().use { output ->
                        val content = content(download, entry, inflater)
                        while (true) {
                            val count = content.read(buffer)
                            if (count < 0) break
                            written += count
                            if (written - start > entry.size) break
                            output.write(buffer, 0, count)
                            crc.update(buffer, 0, count)
                            onProgress(written)
                        }
                    }
                    if (written - start != entry.size || crc.value != entry.crc) throw ZipException("${entry.name} is damaged")
                }
            }
        } finally {
            inflater.end()
        }
    }

    private fun content(download: Download, entry: Entry, inflater: Inflater): InputStream {
        download.moveTo(entry.headerOffset)
        val header = download.readBytes(HEADER_SIZE)
        if (header.getInt(0) != HEADER_SIGNATURE) throw ZipException("${entry.name} is damaged")
        download.moveTo(download.position + header.u16(26) + header.u16(28))
        val packed = Part(download, entry.compressedSize)
        return when (entry.method) {
            STORED -> packed
            DEFLATED -> {
                inflater.reset()
                // Inflater wants one more byte than the data has.
                InflaterInputStream(SequenceInputStream(packed, ByteArrayInputStream(ByteArray(1))), inflater, BUFFER_SIZE)
            }
            else -> throw ZipException("${entry.name} is compressed in a way that isn't supported")
        }
    }

    private fun readEntry(index: ByteBuffer): Entry {
        val at = index.position()
        if (index.remaining() < INDEX_ENTRY_SIZE || index.getInt(at) != INDEX_ENTRY_SIGNATURE) {
            throw ZipException("The archive's index is damaged")
        }
        val encrypted = index.u16(at + 8) and 1 != 0
        val nameLength = index.u16(at + 28)
        val extraLength = index.u16(at + 30)
        val next = at + INDEX_ENTRY_SIZE + nameLength + extraLength + index.u16(at + 32)
        if (next > index.limit()) throw ZipException("The archive's index is damaged")
        val name = ByteArray(nameLength)
        index.position(at + INDEX_ENTRY_SIZE)
        index.get(name)

        // Values that don't fit are in an extra field instead, in this order.
        val large = largeValues(index, at + INDEX_ENTRY_SIZE + nameLength, extraLength)
        fun value(offset: Int): Long = index.u32(at + offset).let { if (it == IN_EXTRA_FIELD && large.hasRemaining()) large.long else it }
        val size = value(24)
        val compressedSize = value(20)
        val headerOffset = value(42)
        if (size < 0 || compressedSize < 0) throw ZipException("The archive's index is damaged")
        index.position(next)
        return Entry(
            String(name, Charsets.UTF_8), size, compressedSize,
            if (encrypted) ENCRYPTED else index.u16(at + 10), index.u32(at + 16), headerOffset,
        )
    }

    private fun largeValues(index: ByteBuffer, start: Int, length: Int): ByteBuffer {
        var at = start
        while (at + 4 <= start + length) {
            val fieldSize = index.u16(at + 2)
            if (index.u16(at) == LARGE_VALUES_FIELD && at + 4 + fieldSize <= start + length) {
                val bytes = ByteArray(fieldSize - fieldSize % Long.SIZE_BYTES) { index.get(at + 4 + it) }
                return ByteBuffer.wrap(bytes).order(ByteOrder.LITTLE_ENDIAN)
            }
            at += 4 + fieldSize
        }
        return ByteBuffer.allocate(0)
    }

    /** Reads the archive from any offset, and continues where it was when the connection drops. */
    private inner class Download : InputStream() {
        var position = 0L
            private set
        private var connection: InputStream? = null

        fun moveTo(offset: Long) {
            if (offset !in 0..size) throw ZipException("The archive is damaged")
            if (offset - position !in 0..MAX_SKIP) {
                close()
                position = offset
            }
            val skipped = ByteArray(minOf(BUFFER_SIZE.toLong(), offset - position).toInt())
            while (position < offset) read(skipped, 0, minOf(skipped.size.toLong(), offset - position).toInt())
        }

        fun readBytes(length: Int): ByteBuffer {
            val bytes = ByteArray(length)
            var done = 0
            while (done < length) done += read(bytes, done, length - done)
            return ByteBuffer.wrap(bytes).order(ByteOrder.LITTLE_ENDIAN)
        }

        override fun read(): Int = ByteArray(1).let { read(it, 0, 1); it[0].toInt() and 0xff }

        /** Reading past the end is an error, as callers know how much there is. */
        override fun read(bytes: ByteArray, offset: Int, length: Int): Int {
            if (length == 0) return 0
            if (position >= size) throw ZipException("The archive is cut off")
            var failures = 0
            while (true) {
                try {
                    val source = connection ?: open(position).also { connection = it }
                    val count = source.read(bytes, offset, length)
                    if (count <= 0) throw EOFException("The connection ended early")
                    position += count
                    return count
                } catch (e: IOException) {
                    close()
                    val refused = e is RomMHttpException && e.code in 400..499
                    if (refused || ++failures == MAX_FAILURES) throw e
                    Thread.sleep(retryDelayMs * failures)
                }
            }
        }

        override fun close() {
            connection?.let { runCatching { it.close() } }
            connection = null
        }
    }

    /** The next [left] bytes of the download. */
    private class Part(private val download: Download, private var left: Long) : InputStream() {
        override fun read(): Int = ByteArray(1).let { if (read(it, 0, 1) < 0) -1 else it[0].toInt() and 0xff }

        override fun read(bytes: ByteArray, offset: Int, length: Int): Int {
            if (left == 0L) return -1
            return download.read(bytes, offset, minOf(length.toLong(), left).toInt()).also { left -= it }
        }
    }

    private fun ByteBuffer.u16(at: Int): Int = getShort(at).toInt() and 0xffff

    private fun ByteBuffer.u32(at: Int): Long = getInt(at).toLong() and 0xffffffffL

    private companion object {
        const val HEADER_SIGNATURE = 0x04034b50
        const val HEADER_SIZE = 30
        const val INDEX_ENTRY_SIGNATURE = 0x02014b50
        const val INDEX_ENTRY_SIZE = 46
        const val END_SIGNATURE = 0x06054b50
        const val END_SIZE = 22
        const val LOCATOR_SIGNATURE = 0x07064b50
        const val LOCATOR_SIZE = 20
        const val LARGE_END_SIGNATURE = 0x06064b50
        const val LARGE_END_SIZE = 56
        const val LARGE_VALUES_FIELD = 1
        const val IN_EXTRA_FIELD = 0xffffffffL

        const val STORED = 0
        const val DEFLATED = 8
        const val ENCRYPTED = -1

        /** The end record with the longest comment, and the locator before it. */
        const val MAX_TAIL = (END_SIZE + 0xffff + LOCATOR_SIZE).toLong()
        const val MAX_INDEX = 64L * 1024 * 1024
        const val BUFFER_SIZE = 64 * 1024

        /** Reading on is faster than a new request up to about this many bytes. */
        const val MAX_SKIP = 1024L * 1024
        const val MAX_FAILURES = 5
        const val RETRY_DELAY_MS = 1_000L
    }
}
