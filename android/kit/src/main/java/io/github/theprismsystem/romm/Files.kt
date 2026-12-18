// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm

import java.io.File
import java.io.IOException

/** Marks a file still being written, next to the one it will replace. */
internal const val PARTIAL_SUFFIX = ".romm-partial"

/** A hidden name next to this file. */
internal fun File.hiddenSibling(suffix: String) = File(parentFile, ".$name$suffix")

internal fun File.moveTo(target: File) {
    if (!renameTo(target)) throw IOException("Could not replace ${target.path}")
}

/** Replaces the file in one step, so a crash or a full device leaves the old one. */
internal fun File.writeAtomically(bytes: ByteArray) {
    parentFile?.mkdirs()
    val partial = hiddenSibling(PARTIAL_SUFFIX)
    try {
        partial.writeBytes(bytes)
        partial.moveTo(this)
    } catch (e: IOException) {
        partial.delete()
        throw e
    }
}
