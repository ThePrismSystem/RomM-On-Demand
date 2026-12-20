// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm.sync

import android.util.Log
import androidx.appcompat.app.AppCompatActivity
import io.github.theprismsystem.romm.RomMManager
import io.github.theprismsystem.romm.RomMPaths
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.suspendCancellableCoroutine
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeoutOrNull
import java.lang.ref.WeakReference
import kotlin.coroutines.resume

/** A game's saves come down and a streamed one connects before it starts, and its saves go up after. */
object RomMGameSession {
    private const val TAG = "RomM"
    private const val CONNECT_TIMEOUT_MS = 15_000L

    private var screen: WeakReference<AppCompatActivity>? = null
    private val pickerHost = SavePickerHost { screen?.get()?.supportFragmentManager }
    private var playing: String? = null // guarded by this

    /** Whether a game was prepared and hasn't [stopped]. */
    val isPlaying: Boolean get() = synchronized(this) { playing != null }

    /** The screen that can ask the player which saves to use. */
    fun attach(activity: AppCompatActivity) {
        screen = WeakReference(activity)
    }

    /** The path of the game being played. */
    internal val playingPath: String? get() = synchronized(this) { playing }

    /** Whether a game can be played. */
    enum class Start { READY, UNREACHABLE, NOT_IN_ROMM }

    /**
     * Returns when the game at [path] can start, or why it can't: for a game in RomM, once it can be
     * read; for any game, once its saves are in place. Cancelling it ends the game again.
     */
    suspend fun start(path: String): Start = try {
        withContext(Dispatchers.IO) { getReady(path) }
    } catch (e: CancellationException) {
        if (playingPath == path) stopped()
        throw e
    }

    private suspend fun getReady(path: String): Start {
        if (!RomMManager.isInitialized || !RomMManager.prefs.hasCredentials) {
            return if (RomMPaths.isRomMPath(path)) Start.NOT_IN_ROMM else Start.READY
        }
        if (RomMPaths.isRomMPath(path)) {
            if (RomMManager.fileForPath(path) == null && RomMManager.ensureConnected()) RomMManager.refreshLibrary()
            if (RomMManager.fileForPath(path) == null) {
                return if (RomMManager.isConnected()) Start.NOT_IN_ROMM else Start.UNREACHABLE
            }
            if (withTimeoutOrNull(CONNECT_TIMEOUT_MS) { RomMManager.ensureConnected() } != true) return Start.UNREACHABLE
        }
        RomMManager.host.learnGame(path)
        prepare(path)
        return if (RomMPaths.isRomMPath(path) && !RomMManager.isConnected()) Start.UNREACHABLE else Start.READY
    }

    /** Returns when the game at [path] can load. */
    suspend fun prepare(path: String) {
        if (!RomMManager.isInitialized) return
        synchronized(this) { playing = path }
        withContext(Dispatchers.Main) {
            suspendCancellableCoroutine { waiting ->
                val held = runCatching {
                    RomMSaveSync.holdBoot(path, pickerHost) {
                        // Uses up the pass, or starting the game again within a minute would skip its saves.
                        RomMSaveSync.holdBoot(path, { null }) {}
                        if (waiting.isActive) waiting.resume(Unit)
                    }
                }.onFailure { Log.w(TAG, "Preparing the game failed: ${it.message}") }.getOrDefault(false)
                if (!held) waiting.resume(Unit)
            }
        }
    }

    /** Call once the game has ended and its save is written. */
    fun stopped() {
        val path = synchronized(this) { playing.also { playing = null } } ?: return
        RomMSaveSync.afterExit(path)
    }

    /** The same for the game at [path], while another may have started. */
    internal fun stopped(path: String) {
        synchronized(this) { if (playing == path) playing = null }
        RomMSaveSync.afterExit(path)
    }
}
