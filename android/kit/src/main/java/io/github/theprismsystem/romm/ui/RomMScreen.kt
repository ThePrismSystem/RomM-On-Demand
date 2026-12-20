// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm.ui

import android.content.Context
import android.os.Bundle
import androidx.appcompat.app.AppCompatActivity
import io.github.theprismsystem.romm.RomMManager

/** A screen of the kit, with the host's context and theme. */
abstract class RomMScreen : AppCompatActivity() {
    override fun attachBaseContext(base: Context) =
        super.attachBaseContext(if (RomMManager.isInitialized) RomMManager.host.screenContext(base) else base)

    override fun onCreate(savedInstanceState: Bundle?) {
        if (RomMManager.isInitialized) RomMManager.host.applyTheme(this)
        super.onCreate(savedInstanceState)
    }
}
