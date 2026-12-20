// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm.ui

import android.content.Context
import android.content.Intent
import android.os.Bundle
import android.view.Gravity
import android.view.ViewGroup.LayoutParams
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.TextView
import androidx.appcompat.app.AppCompatActivity
import androidx.core.content.IntentCompat
import androidx.lifecycle.lifecycleScope
import com.google.android.material.dialog.MaterialAlertDialogBuilder
import com.google.android.material.progressindicator.CircularProgressIndicator
import io.github.theprismsystem.romm.R
import io.github.theprismsystem.romm.RomMManager
import io.github.theprismsystem.romm.sync.RomMGameSession
import io.github.theprismsystem.romm.sync.RomMGameSession.Start
import kotlinx.coroutines.launch

/**
 * Gets a game ready, with a question about its saves if there is one, and then opens the host's own
 * screen for it. For a host whose game runs in another process, or in a screen that can't ask.
 */
class RomMPlayActivity : AppCompatActivity() {
    companion object {
        private const val PATH = "romm.path"
        private const val GAME = "romm.game"
        private const val GAP_DP = 16

        /** Plays the game at [path] on the screen that [game] opens. */
        @JvmStatic
        fun intent(context: Context, path: String, game: Intent): Intent =
            Intent(context, RomMPlayActivity::class.java).putExtra(PATH, path).putExtra(GAME, game)
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        if (RomMManager.isInitialized) RomMManager.host.applyTheme(this)
        super.onCreate(savedInstanceState)
        val path = intent.getStringExtra(PATH)
        val game = IntentCompat.getParcelableExtra(intent, GAME, Intent::class.java)
        if (path == null || game == null) return finish()
        setContentView(content())
        RomMGameSession.attach(this)
        lifecycleScope.launch {
            when (RomMGameSession.start(path)) {
                Start.READY -> {
                    startActivity(game)
                    finish()
                }
                Start.UNREACHABLE -> fail(R.string.romm_stream_unavailable)
                Start.NOT_IN_ROMM -> fail(R.string.romm_game_not_found)
            }
        }
    }

    private fun fail(message: Int) {
        RomMGameSession.stopped()
        MaterialAlertDialogBuilder(this)
            .setMessage(message)
            .setPositiveButton(android.R.string.ok, null)
            .setOnDismissListener { finish() }
            .show()
    }

    private fun content() = FrameLayout(this).apply {
        val gap = (GAP_DP * resources.displayMetrics.density).toInt()
        val column = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            gravity = Gravity.CENTER_HORIZONTAL
            addView(CircularProgressIndicator(context).apply { isIndeterminate = true })
            addView(TextView(context).apply {
                setText(R.string.romm_game_starting)
                setPadding(gap, gap, gap, gap)
            })
        }
        addView(column, FrameLayout.LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.WRAP_CONTENT, Gravity.CENTER))
    }
}
