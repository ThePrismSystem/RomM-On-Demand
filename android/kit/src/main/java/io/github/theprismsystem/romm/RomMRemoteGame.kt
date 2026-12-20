// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm

import android.content.ContentProviderClient
import android.content.Context
import android.os.Binder
import android.os.Bundle
import androidx.core.os.bundleOf
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.flow
import kotlinx.coroutines.flow.flowOn

/**
 * A game in a process of its own, as seen from that process. The app's main process has
 * [RomMManager] and serves the game through [RomMFilesProvider]. While the game runs it is kept
 * alive, and when the game's process ends, however that happens, the saves go to RomM.
 */
class RomMRemoteGame private constructor(private val provider: ContentProviderClient) {
    companion object {
        private const val OVERLAY_EVERY_MS = 500L

        internal const val BEGIN = "romm.begin"
        internal const val RESTARTING = "romm.restarting"
        internal const val FRAME_SHOWN = "romm.frameShown"
        internal const val OVERLAY = "romm.overlay"
        internal const val PROCESS = "process"
        internal const val NUMBERS = "numbers"
        internal const val STATS = "stats"

        /** Call when the game's screen is created, after RomMGameSession.start in the main process. */
        @JvmStatic
        fun begin(context: Context): RomMRemoteGame? =
            context.contentResolver.acquireContentProviderClient(RomMFileAddress.authority(context))
                ?.let(::RomMRemoteGame)?.also { it.call(BEGIN) }
    }

    private val process = Binder()

    internal val overlay: Flow<OverlayState> = flow {
        while (true) {
            val state = call(OVERLAY)
            state?.getLongArray(NUMBERS)?.let { emit(OverlayState.of(it, state.getString(STATS))) }
            delay(OVERLAY_EVERY_MS)
        }
    }.flowOn(Dispatchers.IO)

    /** The game has drawn something. */
    fun frameShown() {
        call(FRAME_SHOWN)
    }

    /** This process is about to end, and the game goes on in a new one. */
    fun restarting() {
        call(RESTARTING)
    }

    private fun call(method: String): Bundle? =
        runCatching { provider.call(method, null, bundleOf(PROCESS to process)) }.getOrNull()
}
