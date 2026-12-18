// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm.ui

import android.content.Context
import android.util.AttributeSet
import android.view.ViewGroup
import android.widget.LinearLayout
import android.widget.TextView
import androidx.core.view.isVisible
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.findViewTreeLifecycleOwner
import androidx.lifecycle.lifecycleScope
import androidx.lifecycle.repeatOnLifecycle
import com.google.android.material.progressindicator.LinearProgressIndicator
import io.github.theprismsystem.romm.R
import io.github.theprismsystem.romm.RomMManager
import kotlinx.coroutines.Job
import kotlinx.coroutines.launch

/** A slim bar over the game list while it reads RomM games; hidden otherwise. */
class RomMScanBar @JvmOverloads constructor(
    context: Context,
    attrs: AttributeSet? = null,
) : LinearLayout(context, attrs) {
    private val label = TextView(context).apply {
        setTextAppearance(com.google.android.material.R.style.TextAppearance_Material3_BodySmall)
    }
    private val bar = LinearProgressIndicator(context).apply { max = PROGRESS_MAX }
    private var watching: Job? = null

    init {
        orientation = VERTICAL
        val padding = (PADDING_DP * resources.displayMetrics.density).toInt()
        setPadding(padding, padding, padding, padding)
        addView(label)
        addView(bar, LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT))
        isVisible = false
    }

    override fun onAttachedToWindow() {
        super.onAttachedToWindow()
        if (!RomMManager.isInitialized) return
        val owner = findViewTreeLifecycleOwner() ?: return
        watching = owner.lifecycleScope.launch {
            owner.repeatOnLifecycle(Lifecycle.State.STARTED) {
                RomMManager.scan.collect { scan ->
                    val overall = scan?.overall
                    isVisible = overall != null && overall.total > 0
                    if (overall != null) {
                        label.text = context.getString(R.string.romm_scan_progress, overall.read, overall.total)
                        bar.setProgressCompat((overall.fraction * PROGRESS_MAX).toInt(), true)
                    }
                }
            }
        }
    }

    override fun onDetachedFromWindow() {
        watching?.cancel()
        watching = null
        super.onDetachedFromWindow()
    }

    private companion object {
        const val PROGRESS_MAX = 1000
        const val PADDING_DP = 8
    }
}
