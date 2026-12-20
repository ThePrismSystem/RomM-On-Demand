// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm.ui

import android.content.Context
import android.view.ContextThemeWrapper
import android.view.LayoutInflater
import com.google.android.material.R
import io.github.theprismsystem.romm.RomMManager

/** This context for Material views, with a theme of its own if the host's isn't a Material one. */
internal fun Context.forMaterialViews(): Context {
    val attributes = obtainStyledAttributes(intArrayOf(R.attr.colorSurface))
    val isMaterial = attributes.hasValue(0)
    attributes.recycle()
    return if (isMaterial) this else MaterialContext(this)
}

private class MaterialContext(host: Context) :
    ContextThemeWrapper(host, host.resources.newTheme().apply { applyStyle(RomMManager.host.materialTheme(host), true) }) {
    /** The host's own inflater would create its kind of views, which don't know Material's colors. */
    private val inflater by lazy { LayoutInflater.from(applicationContext).cloneInContext(this) }

    override fun getSystemService(name: String): Any? =
        if (name == LAYOUT_INFLATER_SERVICE) inflater else super.getSystemService(name)
}
