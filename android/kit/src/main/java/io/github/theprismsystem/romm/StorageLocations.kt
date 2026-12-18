// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm

import android.content.Context
import android.os.Environment
import android.os.storage.StorageManager
import java.io.File

/** The drives the storage cache can live on: the app's own folder on each mounted volume. */
object StorageLocations {
    data class Location(val path: String, val label: String, val freeBytes: Long)

    fun list(context: Context): List<Location> {
        val storage = context.getSystemService(StorageManager::class.java)
        val dirs = usable(context.getExternalFilesDirs(null).toList()) {
            Environment.getExternalStorageState(it) == Environment.MEDIA_MOUNTED
        }
        return dirs.mapIndexed { index, dir ->
            val label = storage?.getStorageVolume(dir)?.getDescription(context)
                ?: context.getString(if (index == 0) R.string.romm_storage_internal else R.string.romm_storage_external)
            Location(dir.path, label, dir.usableSpace)
        }
    }

    /** Whether the chosen drive is gone (an SD card taken out); the cache then runs from RAM only. */
    fun isMissing(chosen: String?, available: List<String>): Boolean = chosen != null && chosen !in available

    /** The folders that exist on a mounted volume; Android lists a removed card's folder as null. */
    fun usable(dirs: List<File?>, mounted: (File) -> Boolean): List<File> = dirs.filterNotNull().filter(mounted)
}
