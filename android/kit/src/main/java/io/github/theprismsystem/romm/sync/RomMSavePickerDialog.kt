// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm.sync

import android.app.Dialog
import android.content.DialogInterface
import android.os.Bundle
import android.text.format.Formatter
import android.view.LayoutInflater
import android.view.View
import android.widget.CheckBox
import android.widget.LinearLayout
import android.widget.RadioButton
import android.widget.RadioGroup
import android.widget.TextView
import androidx.fragment.app.DialogFragment
import com.google.android.material.dialog.MaterialAlertDialogBuilder
import kotlinx.serialization.json.Json
import io.github.theprismsystem.romm.R
import io.github.theprismsystem.romm.ui.forMaterialViews
import java.time.OffsetDateTime
import java.time.ZoneId
import java.time.format.DateTimeFormatter
import java.time.format.FormatStyle

/** Lets the player pick which RomM in-game save and save states to put on the device. */
class RomMSavePickerDialog : DialogFragment() {
    private val requestKey: String get() = requireArguments().getString(ARG_REQUEST)!!

    override fun onCreateDialog(savedInstanceState: Bundle?): Dialog {
        val offer = json.decodeFromString(SaveOffer.serializer(), requireArguments().getString(ARG_OFFER)!!)
        val context = requireContext().forMaterialViews()
        val view = LayoutInflater.from(context).inflate(R.layout.romm_save_picker_dialog, null)
        view.findViewById<TextView>(R.id.romm_saves_intro)
            .setText(if (offer.anytime) R.string.romm_saves_intro_anytime else R.string.romm_saves_intro)

        val saves = view.findViewById<RadioGroup>(R.id.romm_saves_versions)
        val hasSaves = offer.saves.isNotEmpty()
        showIf(hasSaves, view.findViewById(R.id.romm_saves_header), saves)
        if (hasSaves) {
            for (version in offer.saves) {
                addChoice(saves, version.id,
                    if (version.onThor) getString(R.string.romm_saves_on_device, label(version)) else label(version))
            }
            addChoice(saves, KEEP, getString(if (offer.thorHasSave) R.string.romm_saves_keep else R.string.romm_saves_no_save))
            saves.check(saves.findViewWithTag<RadioButton>(offer.preselectedSave ?: KEEP).id)
        }

        val states = view.findViewById<LinearLayout>(R.id.romm_saves_states)
        val boxes = offer.states.map { state ->
            val box = CheckBox(context).apply {
                text = getString(R.string.romm_saves_slot, state.slot, label(state.version))
                isChecked = offer.statesChecked
            }
            states.addView(box)
            box to state.slot
        }
        showIf(offer.states.isNotEmpty(), view.findViewById(R.id.romm_saves_states_header), states,
            view.findViewById(R.id.romm_saves_state_note))

        fun selection() = SaveSelection(
            (saves.findViewById<RadioButton>(saves.checkedRadioButtonId)?.tag as Long?)?.takeIf { it != KEEP },
            boxes.filter { it.first.isChecked }.map { it.second }.toSet(),
        )

        return MaterialAlertDialogBuilder(context)
            .setTitle(offer.title)
            .setView(view)
            .setPositiveButton(R.string.romm_saves_use) { _, _ -> use(offer, selection()) }
            .setNegativeButton(if (offer.anytime) R.string.romm_cancel else R.string.romm_saves_start_without) { _, _ ->
                RomMSaveSync.answer(requestKey, if (offer.anytime) null else SaveSelection.NONE)
            }
            .create()
            .apply { setCanceledOnTouchOutside(false) }
    }

    override fun onCancel(dialog: DialogInterface) {
        super.onCancel(dialog)
        RomMSaveSync.answer(requestKey, null)
    }

    /** From the menu, asks first when the choice replaces something on the device. */
    private fun use(offer: SaveOffer, selection: SaveSelection) {
        val key = requestKey
        val replacesSave = selection.saveId != null && offer.thorHasSave &&
            offer.saves.none { it.id == selection.saveId && it.onThor }
        val replacesState = offer.states.any { it.slot in selection.stateSlots && it.thorHasState && !it.version.onThor }
        if (!offer.anytime || (!replacesSave && !replacesState)) {
            RomMSaveSync.answer(key, selection)
            return
        }
        MaterialAlertDialogBuilder(requireActivity().forMaterialViews())
            .setTitle(R.string.romm_saves_replace_title)
            .setMessage(R.string.romm_saves_replace_message)
            .setPositiveButton(R.string.romm_saves_replace) { _, _ -> RomMSaveSync.answer(key, selection) }
            .setNegativeButton(R.string.romm_cancel) { _, _ -> RomMSaveSync.answer(key, null) }
            .setOnCancelListener { RomMSaveSync.answer(key, null) }
            .show()
    }

    private fun addChoice(group: RadioGroup, id: Long, text: String) {
        group.addView(RadioButton(group.context).apply {
            this.id = View.generateViewId()
            tag = id
            this.text = text
        })
    }

    private fun label(version: OfferedVersion): String {
        val date = version.updatedAt
            ?.let { runCatching { OffsetDateTime.parse(it).atZoneSameInstant(ZoneId.systemDefault()).format(DATE_FORMAT) }.getOrNull() }
            ?: getString(R.string.romm_saves_unknown_date)
        val size = version.sizeBytes?.let { Formatter.formatShortFileSize(requireContext(), it) } ?: return date
        return "$date · $size"
    }

    private fun showIf(visible: Boolean, vararg views: View) {
        for (view in views) view.visibility = if (visible) View.VISIBLE else View.GONE
    }

    companion object {
        private const val ARG_REQUEST = "request"
        private const val ARG_OFFER = "offer"
        private const val KEEP = -1L
        private val json = Json { ignoreUnknownKeys = true }
        private val DATE_FORMAT = DateTimeFormatter.ofLocalizedDateTime(FormatStyle.MEDIUM, FormatStyle.SHORT)

        fun newInstance(requestKey: String, offer: SaveOffer) = RomMSavePickerDialog().apply {
            arguments = Bundle().apply {
                putString(ARG_REQUEST, requestKey)
                putString(ARG_OFFER, json.encodeToString(SaveOffer.serializer(), offer))
            }
        }
    }
}
