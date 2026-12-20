// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm.sync

import android.util.Log
import androidx.appcompat.app.AppCompatActivity
import io.github.theprismsystem.romm.RomMManager
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.suspendCancellableCoroutine
import kotlinx.coroutines.withContext
import java.lang.ref.WeakReference
import kotlin.coroutines.resume

/** A game's saves come down and a streamed one connects before it starts, and its saves go up after. */
object RomMGameSession {
    private const val TAG = "RomM"

    private var screen: WeakReference<AppCompatActivity>? = null
    private val pickerHost = SavePickerHost { screen?.get()?.supportFragmentManager }
    private var playing: String? = null // guarded by this

    /** Whether a game was prepared and hasn't [stopped]. */
    val isPlaying: Boolean get() = synchronized(this) { playing != null }

    /** The screen that can ask the player which saves to use. */
    fun attach(activity: AppCompatActivity) {
        screen = WeakReference(activity)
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
}
