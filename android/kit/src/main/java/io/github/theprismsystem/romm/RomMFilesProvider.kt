// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm

import android.content.ContentProvider
import android.content.ContentValues
import android.database.Cursor
import android.database.MatrixCursor
import android.net.Uri
import android.os.Bundle
import android.os.Handler
import android.os.HandlerThread
import android.os.IBinder
import android.os.ParcelFileDescriptor
import android.os.ProxyFileDescriptorCallback
import android.os.storage.StorageManager
import android.provider.DocumentsContract.Document
import android.system.ErrnoException
import android.system.OsConstants
import androidx.core.os.bundleOf
import io.github.theprismsystem.romm.sync.GameProcesses
import io.github.theprismsystem.romm.sync.RomMGameSession
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeoutOrNull
import java.io.FileNotFoundException

/**
 * Gives the games in RomM addresses that open like those of files on the device, and downloads what
 * is read from them. It is for an emulator that opens files by address or by file descriptor, also
 * from a process other than the app's own.
 *
 * The host lists it in its manifest with the authority `${applicationId}.romm`, for the process that
 * starts [RomMManager]. [RomMFileAddress] makes the addresses.
 */
class RomMFilesProvider : ContentProvider() {
    private companion object {
        const val MIME_TYPE = "application/octet-stream"
        const val CONNECT_TIMEOUT_MS = 15_000L
        val COLUMNS = arrayOf(
            Document.COLUMN_DOCUMENT_ID,
            Document.COLUMN_DISPLAY_NAME,
            Document.COLUMN_MIME_TYPE,
            Document.COLUMN_SIZE,
            Document.COLUMN_LAST_MODIFIED,
            Document.COLUMN_FLAGS,
        )
    }

    private val processes = GameProcesses<IBinder>()

    override fun onCreate() = true

    /** What [RomMRemoteGame] asks for from the game's process. */
    override fun call(method: String, arg: String?, extras: Bundle?): Bundle? {
        if (!RomMManager.isInitialized) return null
        val process = extras?.getBinder(RomMRemoteGame.PROCESS)
        when (method) {
            RomMRemoteGame.BEGIN -> begin(process ?: return null)
            RomMRemoteGame.RESTARTING -> processes.restarting(process ?: return null)
            RomMRemoteGame.FRAME_SHOWN -> RomMNative.frameShown()
            RomMRemoteGame.OVERLAY -> {
                val stats = if (RomMManager.host.streamingStats?.enabled == true) RomMNative.streamingPanel() else null
                val state = OverlayState(RomMManager.launchProgress.value, RomMManager.streamWait.value, stats)
                return bundleOf(RomMRemoteGame.NUMBERS to state.numbers(), RomMRemoteGame.STATS to state.stats)
            }
        }
        return null
    }

    private fun begin(process: IBinder) {
        processes.began(process, RomMGameSession.playingPath ?: return)
        val onEnd = IBinder.DeathRecipient { processes.ended(process)?.let(RomMGameSession::stopped) }
        // Throws if the process is gone already.
        runCatching { process.linkToDeath(onEnd, 0) }.onFailure { onEnd.binderDied() }
    }

    private fun fileAt(uri: Uri): RomMFile? {
        val game = RomMFileAddress.of(uri) as? RomMFileAddress.Game ?: return null
        val file = if (RomMManager.isInitialized) RomMManager.fileForPath("${RomMPaths.PREFIX}${game.fileId}/") else null
        return file?.takeIf { RomMFileAddress.fits(it, uri.lastPathSegment.orEmpty().substringAfterLast('/')) }
    }

    override fun query(uri: Uri, projection: Array<out String>?, selection: String?, selectionArgs: Array<out String>?, sortOrder: String?): Cursor {
        val columns = projection ?: COLUMNS
        val cursor = MatrixCursor(columns)
        when (RomMFileAddress.of(uri)) {
            is RomMFileAddress.Game -> fileAt(uri)?.let { cursor.addRow(columns.map { column -> valueOf(it, column) }) }
            RomMFileAddress.Folder -> cursor.addRow(columns.map(::valueOfFolder))
            RomMFileAddress.Children -> if (RomMManager.isInitialized) {
                RomMManager.gamePaths() // reads the stored list if that hasn't happened yet
                for (file in RomMManager.catalog.filter(RomMManager.host::isListed)) cursor.addRow(columns.map { column -> valueOf(file, column) })
            }
            null -> Unit
        }
        return cursor
    }

    private fun valueOf(file: RomMFile, column: String): Any? = when (column) {
        Document.COLUMN_DOCUMENT_ID -> RomMFileAddress.documentId(file)
        Document.COLUMN_DISPLAY_NAME -> file.filename
        Document.COLUMN_MIME_TYPE -> MIME_TYPE
        Document.COLUMN_SIZE -> file.sizeBytes
        Document.COLUMN_LAST_MODIFIED, Document.COLUMN_FLAGS -> 0
        else -> null
    }

    private fun valueOfFolder(column: String): Any? = when (column) {
        Document.COLUMN_DOCUMENT_ID -> RomMFileAddress.FOLDER_ID
        Document.COLUMN_DISPLAY_NAME -> "RomM"
        Document.COLUMN_MIME_TYPE -> Document.MIME_TYPE_DIR
        Document.COLUMN_SIZE, Document.COLUMN_LAST_MODIFIED, Document.COLUMN_FLAGS -> 0
        else -> null
    }

    override fun getType(uri: Uri): String = when (RomMFileAddress.of(uri)) {
        RomMFileAddress.Folder, RomMFileAddress.Children -> Document.MIME_TYPE_DIR
        else -> MIME_TYPE
    }

    override fun openFile(uri: Uri, mode: String): ParcelFileDescriptor {
        if (mode != "r") throw FileNotFoundException("Games in RomM can't be changed")
        val file = fileAt(uri) ?: throw FileNotFoundException("RomM doesn't have this game")
        if (runBlocking { withTimeoutOrNull(CONNECT_TIMEOUT_MS) { RomMManager.ensureConnected() } } != true) {
            throw FileNotFoundException("RomM can't be reached")
        }
        val handle = RomMNative.openFile(file.path)
        if (handle == 0L) throw FileNotFoundException("RomM can't open this game")

        // Every file has its own thread, so one that waits for the server doesn't hold up the others.
        val thread = HandlerThread("RomM file ${file.fileId}").apply { start() }
        val streamed = StreamedFile(handle, thread)
        return try {
            requireNotNull(context).getSystemService(StorageManager::class.java)
                .openProxyFileDescriptor(ParcelFileDescriptor.MODE_READ_ONLY, streamed, Handler(thread.looper))
        } catch (e: Exception) {
            streamed.onRelease()
            throw FileNotFoundException("Can't open a game in RomM: ${e.message}")
        }
    }

    private class StreamedFile(private val handle: Long, private val thread: HandlerThread) : ProxyFileDescriptorCallback() {
        private val size = RomMNative.fileSize(handle)

        override fun onGetSize() = size

        override fun onRead(offset: Long, size: Int, data: ByteArray): Int {
            val expected = (this.size - offset).coerceIn(0, size.toLong()).toInt()
            val read = RomMNative.readFile(handle, offset, expected, data)
            if (read < expected) throw ErrnoException("read", OsConstants.EIO)
            return read
        }

        override fun onRelease() {
            RomMNative.closeFile(handle)
            thread.quitSafely()
        }
    }

    override fun insert(uri: Uri, values: ContentValues?) = null

    override fun delete(uri: Uri, selection: String?, selectionArgs: Array<out String>?) = 0

    override fun update(uri: Uri, values: ContentValues?, selection: String?, selectionArgs: Array<out String>?) = 0
}
