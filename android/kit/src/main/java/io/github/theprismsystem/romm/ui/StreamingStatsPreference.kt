// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm.ui

import android.content.Context
import androidx.core.content.edit
import io.github.theprismsystem.romm.StreamingStatsSetting

/** "Show RomM Streaming Stats" on the RomM screen, for a host that shows them with [RomMGameOverlay]. */
class StreamingStatsPreference(context: Context) : StreamingStatsSetting {
    private companion object {
        const val FILE = "romm_overlay"
        const val KEY = "streaming_stats"
    }

    private val preferences by lazy { context.applicationContext.getSharedPreferences(FILE, Context.MODE_PRIVATE) }

    override var enabled: Boolean
        get() = preferences.getBoolean(KEY, false)
        set(value) = preferences.edit { putBoolean(KEY, value) }
}
