// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm

/** For a host that matches the games on the device to those in RomM by the names of their files. */
object RomMGameNames {
    private val TAG = Regex("""\s*(\([^)]*\)|\[[^]]*])""")

    /** A file's name without the extension. */
    fun baseName(fileName: String) = fileName.substringBeforeLast('.')

    private fun matchKey(fileName: String) = baseName(fileName).lowercase()

    /** The games that aren't among those on the device. */
    fun remoteGames(namesOnDevice: List<String>, catalog: List<RomMFile>): List<RomMFile> {
        val onDevice = namesOnDevice.mapTo(HashSet(), ::matchKey)
        return catalog.filter { matchKey(it.filename) !in onDevice }
    }

    /** The games on the device that RomM has as well, by the names of their files without extension. */
    fun links(namesOnDevice: List<String>, catalog: List<RomMFile>): Map<String, RomMGameLink> {
        val inRomM = catalog.sortedByDescending { it.fileId }.associateBy { matchKey(it.filename) }
        return namesOnDevice.mapNotNull { name ->
            inRomM[matchKey(name)]?.let { baseName(name) to RomMGameLink(it.romId, it.fileId, it.filename) }
        }.toMap()
    }

    /**
     * RomM's names for the games, by file ID. The files of a ROM that has several, such as a game and
     * a hack of it, go by their file names.
     */
    fun names(catalog: List<RomMFile>): Map<Long, String> {
        val filesOfRom = catalog.groupingBy { it.romId }.eachCount()
        return catalog.associate { file ->
            val name = baseName(file.filename)
            file.fileId to when {
                filesOfRom.getValue(file.romId) > 1 -> name
                else -> file.romName?.takeIf { it.isNotBlank() } ?: name.replace(TAG, "").trim().ifEmpty { name }
            }
        }
    }
}
