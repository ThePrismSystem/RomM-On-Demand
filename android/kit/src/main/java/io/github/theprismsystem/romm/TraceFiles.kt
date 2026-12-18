// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm

import java.io.File
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

/** The streaming recordings on the device: one file per game start, the last [KEPT] of them. */
object TraceFiles {
    const val FOLDER = "RomM/traces"
    private const val KEPT = 10
    private const val EXTENSION = "rmtr"

    /** The file for a recording that starts at [now], after deleting the oldest to make room. */
    fun next(dir: File, now: Long): File {
        dir.mkdirs()
        dir.listFiles { file -> file.extension == EXTENSION }.orEmpty()
            .sortedByDescending { it.name }.drop(KEPT - 1).forEach { it.delete() }
        val name = SimpleDateFormat("yyyyMMdd-HHmmss", Locale.ROOT).format(Date(now))
        return File(dir, "$name.$EXTENSION")
    }
}
