// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm

import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch

/**
 * Applies cache settings once the player stops changing them: [settleMs] after the last [changed],
 * then every [retryMs] while [apply] returns false because a game is reading from RomM.
 */
internal class CacheApplier(
    private val scope: CoroutineScope,
    private val settleMs: Long,
    private val retryMs: Long,
    private val apply: suspend () -> Boolean,
) {
    private var job: Job? = null

    @Synchronized
    fun changed() {
        job?.cancel()
        job = scope.launch {
            delay(settleMs)
            while (!apply()) delay(retryMs)
        }
    }
}
