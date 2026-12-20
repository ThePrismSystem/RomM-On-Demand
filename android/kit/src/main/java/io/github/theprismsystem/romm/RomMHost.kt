// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm

import androidx.appcompat.app.AppCompatActivity
import java.io.File

/** Whether the host shows [RomMNative.streamingPanel] over a game. */
interface StreamingStatsSetting {
    var enabled: Boolean
}

/** What the kit needs from the emulator app it runs in. */
interface RomMHost {
    /** The RomM platform slugs the engine syncs, as a JSON array, e.g. `["switch"]`. */
    val platformsJson: String

    /** Engine settings tuned for this emulator; the cache sizes are added to them. */
    val engineTuningJson: String

    /** The game-grid tab (named by the host) for each RomM platform slug it plays. */
    val tabsBySlug: Map<String, String>

    /** Whether this emulator has save states the kit can sync. */
    val supportsSaveStates: Boolean

    /**
     * Whether every cover is downloaded after connecting. A host with room for tens of thousands of
     * games turns this off and asks for the covers it shows with [RomMCovers.fetch].
     */
    val downloadsAllCovers: Boolean get() = true

    /** For a host without a settings screen of its own to put "Show RomM Streaming Stats" on. */
    val streamingStats: StreamingStatsSetting? get() = null

    /** The kit keeps its files in `userDirectory()/RomM`. */
    fun userDirectory(): File

    /** Whether [userDirectory] can be used yet. */
    fun directoriesReady(): Boolean = true

    /** Returns once [userDirectory] can be used. */
    suspend fun awaitDirectories() {}

    /** Rebuilds the game list; called on the main thread. */
    fun requestLibraryRescan()

    /** RomM covers were listed for the first time; the grid should draw its covers again. */
    fun onCoversChanged() = requestLibraryRescan()

    /** Whether the host can play a file with this name. */
    fun isSupportedFileName(name: String): Boolean

    /** Applies the host's theme to a kit screen before it is created. */
    fun applyTheme(activity: AppCompatActivity) {}
}
