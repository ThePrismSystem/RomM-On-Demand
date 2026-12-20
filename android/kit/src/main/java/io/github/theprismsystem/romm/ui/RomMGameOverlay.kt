// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm.ui

import android.app.Activity
import android.graphics.Color
import android.graphics.Typeface
import android.view.ContextThemeWrapper
import android.view.Gravity
import android.view.ViewGroup.LayoutParams
import android.widget.FrameLayout
import android.widget.TextView
import androidx.appcompat.app.AppCompatActivity
import androidx.core.view.isVisible
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.lifecycleScope
import androidx.lifecycle.repeatOnLifecycle
import io.github.theprismsystem.romm.OverlayState
import io.github.theprismsystem.romm.RomMManager
import io.github.theprismsystem.romm.RomMNative
import io.github.theprismsystem.romm.RomMRemoteGame
import io.github.theprismsystem.romm.sync.RomMGameSession
import kotlinx.coroutines.Job
import kotlinx.coroutines.MainScope
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.SharingStarted
import kotlinx.coroutines.flow.shareIn
import kotlinx.coroutines.launch
import com.google.android.material.R as MaterialR

/** What RomM shows over a game: the loading bar, and the streaming stats if they are turned on. */
object RomMGameOverlay {
    private const val STATS_EVERY_MS = 1_000L
    private const val STATS_TEXT_SP = 11f
    private const val STATS_PADDING_DP = 8
    private const val STATS_BACKGROUND = 0x99000000.toInt()

    /** Call once the activity has its content. It also becomes the screen that asks about saves. */
    fun addTo(activity: AppCompatActivity) {
        if (!RomMManager.isInitialized) return
        RomMGameSession.attach(activity)

        val stats = addViews(activity, remote = null)
        activity.lifecycleScope.launch {
            activity.repeatOnLifecycle(Lifecycle.State.STARTED) {
                while (true) {
                    show(stats, if (RomMManager.host.streamingStats?.enabled == true) RomMNative.streamingPanel() else null)
                    delay(STATS_EVERY_MS)
                }
            }
        }
    }

    /** The same on a screen without AndroidX's lifecycle. Cancel the job when the screen goes. */
    @JvmStatic
    fun addToPlain(activity: Activity): Job {
        val stats = addViews(activity, remote = null)
        return MainScope().launch {
            while (true) {
                show(stats, if (RomMManager.host.streamingStats?.enabled == true) RomMNative.streamingPanel() else null)
                delay(STATS_EVERY_MS)
            }
        }
    }

    /** The same over a game in a process of its own, for as long as that process runs. */
    @JvmStatic
    fun addTo(activity: Activity, game: RomMRemoteGame) {
        val scope = MainScope()
        val states = game.overlay.shareIn(scope, SharingStarted.Eagerly, replay = 1)
        val stats = addViews(activity, states)
        scope.launch { states.collect { show(stats, it.stats) } }
    }

    private fun show(view: TextView, text: String?) {
        view.isVisible = !text.isNullOrEmpty()
        view.text = text
    }

    /** Returns the view for the stats. */
    private fun addViews(activity: Activity, remote: Flow<OverlayState>?): TextView {
        val context = ContextThemeWrapper(activity, MaterialR.style.Theme_Material3_Dark_NoActionBar)
        val overlay = FrameLayout(context)
        activity.addContentView(overlay, LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.MATCH_PARENT))
        RomMLaunchBar.addTo(overlay, remote)

        val padding = (STATS_PADDING_DP * context.resources.displayMetrics.density).toInt()
        val stats = TextView(context).apply {
            isVisible = false
            textSize = STATS_TEXT_SP
            typeface = Typeface.MONOSPACE
            setTextColor(Color.WHITE)
            setBackgroundColor(STATS_BACKGROUND)
            setPadding(padding, padding, padding, padding)
        }
        overlay.addView(stats, FrameLayout.LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.WRAP_CONTENT, Gravity.TOP or Gravity.START))
        return stats
    }
}
