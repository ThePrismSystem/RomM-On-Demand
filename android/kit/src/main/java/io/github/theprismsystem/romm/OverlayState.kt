// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm

/** What is shown over a game, in a form that another process can ask for. */
internal data class OverlayState(val progress: LaunchProgress?, val wait: StreamWait, val stats: String?) {
    fun numbers() = longArrayOf(
        wait.ordinal.toLong(),
        if (progress != null) 1 else 0,
        progress?.loadedBytes ?: 0,
        progress?.expectedBytes ?: UNKNOWN,
        progress?.bytesPerSecond ?: 0,
        progress?.waitedMs ?: 0,
    )

    companion object {
        private const val UNKNOWN = -1L

        fun of(numbers: LongArray, stats: String?): OverlayState {
            val (wait, loading, loaded, expected, speed) = numbers
            val progress = LaunchProgress(loaded, expected.takeIf { it != UNKNOWN }, speed, numbers.last())
            return OverlayState(progress.takeIf { loading != 0L }, StreamWait.entries[wait.toInt()], stats)
        }
    }
}
