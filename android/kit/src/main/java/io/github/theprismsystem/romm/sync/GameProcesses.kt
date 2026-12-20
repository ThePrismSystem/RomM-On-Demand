// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm.sync

/** The games that run in processes of their own. */
internal class GameProcesses<P> {
    private val games = HashMap<P, String>() // guarded by this

    @Synchronized
    fun began(process: P, path: String) {
        games[process] = path
    }

    /** The game goes on in another process, so the end of this one isn't its end. */
    @Synchronized
    fun restarting(process: P) {
        games -= process
    }

    /** The path of the game that ended with [process]. */
    @Synchronized
    fun ended(process: P): String? = games.remove(process)
}
