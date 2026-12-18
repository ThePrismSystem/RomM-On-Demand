// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm.sync

/**
 * Writes from a pull are applied through this gate. Once the game boots (or the pull times out)
 * the gate closes, so a download that finishes late can never touch files in use.
 */
class BootGate {
    private var closed = false

    fun close() = synchronized(this) { closed = true }

    /** Runs [action] unless the game has already booted; returns whether it ran. */
    fun write(action: () -> Unit): Boolean {
        synchronized(this) {
            if (closed) return false
            action()
            return true
        }
    }
}

/**
 * The gates of saves being put in place from a game's menu, by game path. Starting the game closes
 * its gate, so a version picked just before can't replace files the game is using.
 */
class MenuGates {
    private val gates = HashMap<String, BootGate>()

    @Synchronized
    fun open(path: String): BootGate = BootGate().also { gates.put(path, it)?.close() }

    @Synchronized
    fun close(path: String) {
        gates.remove(path)?.close()
    }
}
