// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm

import androidx.annotation.Keep

/** The RomM-On-Demand engine, through the kit's native glue (android/native/RomMJni.cpp) in the host's JNI library. */
@Keep
object RomMNative {
    // romm_result_t values used by the Kotlin side.
    const val OK = 0
    const val ERROR_INVALID_STATE = 2
    const val ERROR_AUTHENTICATION = 4
    const val ERROR_NETWORK = 5
    const val ERROR_BUFFER_TOO_SMALL = 12

    // romm_protocol_status_t values.
    const val PROTOCOL_HTTPS_AVAILABLE = 0
    const val PROTOCOL_HTTP_APPROVAL_REQUIRED = 1
    const val PROTOCOL_CERTIFICATE_FAILURE = 2
    const val PROTOCOL_UNAVAILABLE = 3

    @JvmStatic external fun initialize(stateDir: String, platformsJson: String): Int

    @JvmStatic external fun setCaBundle(pem: String): Int

    /** Returns [result, protocol status]. */
    @JvmStatic external fun probeProtocol(server: String): IntArray

    @JvmStatic external fun configureSession(
        server: String,
        username: String,
        password: String,
        allowHttp: Boolean,
    ): Int

    @JvmStatic external fun forgetConnection(): Int

    @JvmStatic external fun connect(synchronize: Boolean): Int

    @JvmStatic external fun disconnect(): Int

    /** Downloads the whole file in the background from the moment the host opens it, and shows it in the stats panel. */
    @JvmStatic external fun prefetchFile(fileId: Long): Int

    /**
     * How far the game of the last [prefetchFile] has loaded: 1 while it loads, the milliseconds it
     * waited, the bytes it read, the download speed in bytes per second, and the [StreamWait].
     */
    @JvmStatic external fun launchProgress(): LongArray?

    /** Opens a game by its `romm://` path. Returns a handle for the next functions, or 0 if that fails. */
    @JvmStatic external fun openFile(path: String): Long

    @JvmStatic external fun fileSize(handle: Long): Long

    /** Returns the number of bytes read, which is lower than [size] at the end of the file or after an error. */
    @JvmStatic external fun readFile(handle: Long, offset: Long, size: Int, data: ByteArray): Int

    @JvmStatic external fun closeFile(handle: Long)

    /** For a host whose native code can't tell the engine about the game's first frame itself. */
    @JvmStatic external fun frameShown()

    /** Ends the reads that wait for the server and fails those that follow, so a game can be stopped. */
    @JvmStatic external fun quitGame()

    /** The game of the last [prefetchFile] has stopped. Its reads waited for the server until here. */
    @JvmStatic external fun endGame()

    /** Records the engine's reads and downloads and the host's slow frames to [path] until [stopTrace]. */
    @JvmStatic external fun startTrace(path: String): Int

    @JvmStatic external fun stopTrace()

    /** Returns [result, published]. */
    @JvmStatic external fun refreshCatalog(reuseStaged: Boolean): IntArray

    @JvmStatic external fun listFiles(): String?

    /** The `romm://` paths that exist, with their sizes. */
    @JvmStatic external fun setKnownFiles(paths: Array<String>, sizes: LongArray)

    @JvmStatic external fun getSettings(): String?

    @JvmStatic external fun setSettings(json: String): Int

    @JvmStatic external fun stats(): String?

    /** Catalog file ids opened since the last call. */
    @JvmStatic external fun takeOpenedFileIds(): LongArray

    @JvmStatic external fun resultString(result: Int): String

    @JvmStatic external fun version(): String

    /** Deletes the storage cache (while connected or not). */
    @JvmStatic external fun clearStorageCache(): Int

    /** The streaming stats panel for the game being played, one line per row, or null. */
    @JvmStatic external fun streamingPanel(): String?
}
