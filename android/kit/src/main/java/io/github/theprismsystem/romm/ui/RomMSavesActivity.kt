// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm.ui

import android.content.Context
import android.content.Intent
import android.graphics.Color
import android.graphics.drawable.ColorDrawable
import android.os.Bundle
import androidx.lifecycle.lifecycleScope
import io.github.theprismsystem.romm.RomMManager
import io.github.theprismsystem.romm.sync.RomMSaveSync
import kotlinx.coroutines.launch

/** The save picker of one game, over a screen that can't show the kit's dialogs. */
class RomMSavesActivity : RomMScreen() {
    companion object {
        private const val PATH = "romm.path"

        @JvmStatic
        fun intent(context: Context, path: String): Intent =
            Intent(context, RomMSavesActivity::class.java).putExtra(PATH, path)
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        if (RomMManager.isInitialized) setTheme(RomMManager.host.materialTheme(this))
        super.onCreate(savedInstanceState)
        window.setBackgroundDrawable(ColorDrawable(Color.TRANSPARENT))
        val path = intent.getStringExtra(PATH)
        if (path == null || !RomMManager.isInitialized) return finish()
        lifecycleScope.launch {
            RomMSaveSync.openPicker(path) { supportFragmentManager }.join()
            finish()
        }
    }
}
