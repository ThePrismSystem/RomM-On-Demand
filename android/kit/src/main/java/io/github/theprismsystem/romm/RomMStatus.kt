// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm

/** The RomM connection as the settings screen shows it. */
sealed interface RomMStatus {
    data object NotConfigured : RomMStatus
    data object SigningIn : RomMStatus
    data object DownloadingList : RomMStatus
    data class Connected(val gameCount: Int) : RomMStatus

    /** [signInRejected]: the server refused the session, as opposed to a later step failing. */
    data class Failed(val message: String, val signInRejected: Boolean = false) : RomMStatus
}
