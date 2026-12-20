// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm.ui

import android.content.Context
import android.graphics.Color
import android.graphics.drawable.GradientDrawable
import android.util.AttributeSet
import android.view.Gravity
import android.view.ViewGroup
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.TextView
import androidx.core.view.isVisible
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.findViewTreeLifecycleOwner
import androidx.lifecycle.lifecycleScope
import androidx.lifecycle.repeatOnLifecycle
import com.google.android.material.progressindicator.LinearProgressIndicator
import io.github.theprismsystem.romm.LaunchProgress
import io.github.theprismsystem.romm.OverlayState
import io.github.theprismsystem.romm.R
import io.github.theprismsystem.romm.RomMManager
import io.github.theprismsystem.romm.StreamWait
import kotlinx.coroutines.Job
import kotlinx.coroutines.MainScope
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.combine
import kotlinx.coroutines.flow.map
import kotlinx.coroutines.launch

/** A slim bar over the game's screen while a streamed game loads or waits for its data; hidden otherwise. */
class RomMLaunchBar @JvmOverloads constructor(
    context: Context,
    attrs: AttributeSet? = null,
) : LinearLayout(context, attrs) {
    private val label = TextView(context).apply {
        setTextAppearance(com.google.android.material.R.style.TextAppearance_Material3_BodySmall)
        setTextColor(Color.WHITE)
        maxLines = 2
    }
    private val bar = LinearProgressIndicator(context).apply { max = PROGRESS_MAX }
    private var watching: Job? = null

    /** Where the bar gets its state from if the game runs in a process without [RomMManager]. */
    internal var remote: Flow<OverlayState>? = null

    init {
        orientation = VERTICAL
        val padding = dp(PADDING_DP)
        setPadding(padding, padding, padding, padding)
        background = GradientDrawable().apply {
            setColor(BACKGROUND)
            cornerRadius = padding.toFloat()
        }
        addView(label)
        addView(
            bar,
            LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT)
                .apply { topMargin = dp(BAR_GAP_DP) }
        )
        isVisible = false
    }

    override fun onAttachedToWindow() {
        super.onAttachedToWindow()
        if (remote == null && !RomMManager.isInitialized) return
        val owner = findViewTreeLifecycleOwner()
        // A NativeActivity has no lifecycle to follow; its bar watches for as long as it's attached.
        watching = if (owner == null) {
            MainScope().launch { watch() }
        } else {
            owner.lifecycleScope.launch { owner.repeatOnLifecycle(Lifecycle.State.STARTED) { watch() } }
        }
    }

    private suspend fun watch() {
        val states = remote?.map { it.progress to it.wait } ?: combine(RomMManager.launchProgress, RomMManager.streamWait, ::Pair)
        states.collect { (progress, wait) -> show(progress, wait) }
    }

    override fun onDetachedFromWindow() {
        watching?.cancel()
        watching = null
        super.onDetachedFromWindow()
    }

    private fun show(progress: LaunchProgress?, wait: StreamWait) {
        val loading = progress?.takeIf { it.visible }
        val text = when (wait) {
            StreamWait.UNREACHABLE -> context.getString(R.string.romm_wait_unreachable)
            StreamWait.SLOW -> context.getString(R.string.romm_wait_slow)
            StreamWait.NONE -> loading?.let(::text)
        }
        isVisible = text != null
        if (text == null) return
        label.text = text
        val fraction = loading?.fraction
        if (bar.isIndeterminate != (fraction == null)) {
            // The indicator may refuse to become indeterminate while it is on screen.
            bar.isVisible = false
            bar.isIndeterminate = fraction == null
            bar.isVisible = true
        }
        if (fraction != null) bar.setProgressCompat((fraction * PROGRESS_MAX).toInt(), true)
    }

    private fun text(progress: LaunchProgress): String {
        val loaded = progress.loadedBytes / MIB
        val expected = progress.expectedBytes
        val amount =
            if (expected == null || progress.fraction == null) context.getString(R.string.romm_launch_loaded, loaded)
            else context.getString(R.string.romm_launch_loaded_of, loaded, expected / MIB)
        if (!progress.arriving) return amount
        return context.getString(R.string.romm_launch_speed, amount, progress.bytesPerSecond.toFloat() / MIB)
    }

    private fun dp(value: Int) = (value * resources.displayMetrics.density).toInt()

    companion object {
        private const val PROGRESS_MAX = 1000
        private const val PADDING_DP = 12
        private const val BAR_GAP_DP = 6
        private const val WIDTH_DP = 320
        private const val MARGIN_DP = 24
        private const val MIB = 1L shl 20
        private const val BACKGROUND = 0xCC000000.toInt()

        /** Puts the bar at the bottom of a game's screen. It shows and hides itself. */
        fun addTo(screen: FrameLayout) = addTo(screen, remote = null)

        internal fun addTo(screen: FrameLayout, remote: Flow<OverlayState>?) {
            val density = screen.resources.displayMetrics.density
            val margin = (MARGIN_DP * density).toInt()
            screen.addView(
                RomMLaunchBar(screen.context).also { it.remote = remote },
                FrameLayout.LayoutParams(
                    (WIDTH_DP * density).toInt(),
                    ViewGroup.LayoutParams.WRAP_CONTENT,
                    Gravity.BOTTOM or Gravity.CENTER_HORIZONTAL
                ).apply { setMargins(margin, margin, margin, margin) }
            )
        }
    }
}
