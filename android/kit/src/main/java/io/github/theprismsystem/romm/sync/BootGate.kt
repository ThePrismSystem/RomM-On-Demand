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
