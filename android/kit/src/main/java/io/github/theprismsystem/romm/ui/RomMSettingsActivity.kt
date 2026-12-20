// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm.ui

import android.content.Context
import android.content.Intent
import android.net.TrafficStats
import android.os.Bundle
import android.os.Process
import android.text.format.Formatter
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.widget.Button
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.RadioButton
import android.widget.RadioGroup
import android.widget.TextView
import android.widget.Toast
import androidx.appcompat.app.AppCompatActivity
import androidx.core.view.isVisible
import androidx.core.widget.doAfterTextChanged
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.lifecycleScope
import androidx.lifecycle.repeatOnLifecycle
import com.google.android.material.chip.Chip
import com.google.android.material.chip.ChipGroup
import com.google.android.material.dialog.MaterialAlertDialogBuilder
import com.google.android.material.materialswitch.MaterialSwitch
import com.google.android.material.progressindicator.CircularProgressIndicator
import com.google.android.material.progressindicator.LinearProgressIndicator
import com.google.android.material.textfield.TextInputEditText
import com.google.android.material.textfield.TextInputLayout
import io.github.theprismsystem.romm.CacheSettings
import io.github.theprismsystem.romm.LibraryScan
import io.github.theprismsystem.romm.LibrarySteps
import io.github.theprismsystem.romm.R
import io.github.theprismsystem.romm.RomMCredentials
import io.github.theprismsystem.romm.RomMManager
import io.github.theprismsystem.romm.RomMServer
import io.github.theprismsystem.romm.RomMStatus
import io.github.theprismsystem.romm.ScanProgress
import io.github.theprismsystem.romm.StorageLocations
import io.github.theprismsystem.romm.sync.RomMSaveSync
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.combine
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

/** Sign-in, library status, save sync and cache settings for RomM. */
class RomMSettingsActivity : AppCompatActivity() {
    private val prefs get() = RomMManager.prefs
    private var busy = false
    private var downloadJob: Job? = null

    private lateinit var status: TextView
    private lateinit var message: TextView
    private lateinit var server: TextInputEditText
    private lateinit var username: TextInputEditText
    private lateinit var password: TextInputEditText
    private lateinit var signIn: Button
    private lateinit var refresh: Button
    private lateinit var signOut: Button
    private lateinit var steps: LinearLayout

    override fun onCreate(savedInstanceState: Bundle?) {
        RomMManager.host.applyTheme(this)
        super.onCreate(savedInstanceState)
        setContentView(R.layout.romm_settings_activity)
        findViewById<com.google.android.material.appbar.MaterialToolbar>(R.id.romm_toolbar)
            .setNavigationOnClickListener { finish() }

        status = findViewById(R.id.romm_status)
        message = findViewById(R.id.romm_message)
        server = findViewById(R.id.romm_server)
        username = findViewById(R.id.romm_username)
        password = findViewById(R.id.romm_password)
        signIn = findViewById(R.id.romm_sign_in)
        refresh = findViewById(R.id.romm_refresh)
        signOut = findViewById(R.id.romm_sign_out)
        steps = findViewById(R.id.romm_steps)

        if (savedInstanceState == null) {
            server.setText(prefs.lastServer)
            username.setText(prefs.lastUsername)
        }
        listOf(server, username, password).forEach { it.doAfterTextChanged { updateButtons() } }
        signIn.setOnClickListener { checkAndSignIn() }
        refresh.setOnClickListener { runBusy { RomMManager.refreshLibrary() } }
        signOut.setOnClickListener { runBusy { RomMManager.signOut() } }

        setUpSync()
        setUpCache()

        lifecycleScope.launch {
            repeatOnLifecycle(Lifecycle.State.STARTED) {
                RomMManager.status.combine(RomMManager.scan) { s, scan -> s to scan }
                    .collect { (s, scan) -> show(s, scan) }
            }
        }
    }

    private fun show(state: RomMStatus, scan: LibraryScan?) {
        val signedIn = state !is RomMStatus.NotConfigured && prefs.hasCredentials
        findViewById<View>(R.id.romm_sign_in_group).isVisible = !signedIn
        findViewById<View>(R.id.romm_signed_in_group).isVisible = signedIn
        status.text = statusText(state)
        findViewById<TextView>(R.id.romm_account).text = getString(R.string.romm_account, prefs.lastUsername, prefs.lastServer)
        showSteps(LibrarySteps.of(state, scan?.overall))
        updateButtons()
    }

    private fun updateButtons() {
        val state = RomMManager.status.value
        signIn.isEnabled = !busy && !server.text.isNullOrBlank() && !username.text.isNullOrBlank() &&
            !password.text.isNullOrEmpty()
        signIn.setText(if (busy) R.string.romm_checking_server else R.string.romm_sign_in)
        refresh.isEnabled = !busy && state !is RomMStatus.SigningIn && state !is RomMStatus.DownloadingList
        signOut.isEnabled = !busy
    }

    private fun runBusy(action: suspend () -> Unit) {
        lifecycleScope.launch {
            busy = true
            updateButtons()
            try {
                action()
            } finally {
                busy = false
                updateButtons()
            }
        }
    }

    private fun checkAndSignIn() {
        val address = server.text.toString()
        message.isVisible = false
        runBusy {
            val probe = withContext(Dispatchers.IO) { RomMManager.probe(RomMServer.probeTarget(address)) }
            when (val step = RomMServer.nextStep(address, probe)) {
                is RomMServer.Step.SignIn -> signInTo(step.url, allowHttp = false)
                is RomMServer.Step.AskHttp -> askHttp(step.url)
                RomMServer.Step.CertificateFailure -> showMessage(R.string.romm_server_certificate)
                RomMServer.Step.Unreachable -> showMessage(R.string.romm_server_unreachable)
            }
        }
    }

    private suspend fun signInTo(url: String, allowHttp: Boolean) {
        RomMManager.signIn(RomMCredentials(url, username.text.toString().trim(), password.text.toString(), allowHttp))
        password.setText("")
    }

    private fun askHttp(url: String) {
        MaterialAlertDialogBuilder(this)
            .setTitle(R.string.romm_http_title)
            .setMessage(R.string.romm_http_message)
            .setPositiveButton(R.string.romm_http_allow) { _, _ -> runBusy { signInTo(url, allowHttp = true) } }
            .setNegativeButton(R.string.romm_cancel, null)
            .show()
    }

    private fun showMessage(text: Int) {
        message.setText(text)
        message.isVisible = true
    }

    private fun statusText(state: RomMStatus): String = when (state) {
        RomMStatus.NotConfigured -> getString(R.string.romm_status_not_configured)
        RomMStatus.SigningIn -> getString(R.string.romm_step_signing_in)
        RomMStatus.DownloadingList -> getString(R.string.romm_step_downloading)
        is RomMStatus.Connected -> getString(R.string.romm_status_connected, state.gameCount)
        is RomMStatus.Failed -> getString(R.string.romm_status_failed, state.message)
    }

    private fun stepText(step: LibrarySteps.Step): String = when (step.kind) {
        LibrarySteps.Kind.SIGNING_IN -> getString(R.string.romm_step_signing_in)
        LibrarySteps.Kind.SIGNED_IN -> getString(R.string.romm_step_signed_in, prefs.lastUsername)
        LibrarySteps.Kind.DOWNLOADING -> getString(R.string.romm_step_downloading)
        LibrarySteps.Kind.FOUND -> getString(R.string.romm_step_found, step.count)
        LibrarySteps.Kind.READING -> getString(R.string.romm_step_reading, step.count, step.total)
        LibrarySteps.Kind.READY -> getString(R.string.romm_step_ready)
        LibrarySteps.Kind.FAILED -> getString(R.string.romm_status_failed, step.message)
    }

    private fun showSteps(list: List<LibrarySteps.Step>) {
        steps.removeAllViews()
        downloadJob?.cancel()
        val iconSize = dp(20)
        for (step in list) {
            val row = LinearLayout(this).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = Gravity.CENTER_VERTICAL
                setPadding(0, dp(4), 0, dp(4))
            }
            val icon: View = when (step.state) {
                LibrarySteps.State.DONE -> ImageView(this).apply { setImageResource(R.drawable.romm_ic_check) }
                LibrarySteps.State.FAILED -> ImageView(this).apply { setImageResource(R.drawable.romm_ic_warning) }
                LibrarySteps.State.ACTIVE -> CircularProgressIndicator(this).apply {
                    isIndeterminate = true
                    indicatorSize = iconSize
                    trackThickness = dp(2)
                }
            }
            row.addView(icon, LinearLayout.LayoutParams(iconSize, iconSize).apply { marginEnd = dp(12) })
            val texts = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }
            texts.addView(TextView(this).apply { text = stepText(step) })
            if (step.kind == LibrarySteps.Kind.READING) {
                texts.addView(
                    LinearProgressIndicator(this).apply {
                        max = PROGRESS_MAX
                        progress = (ScanProgress(step.count, step.total).fraction * PROGRESS_MAX).toInt()
                    },
                    LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT)
                        .apply { topMargin = dp(4) },
                )
            }
            if (step.kind == LibrarySteps.Kind.DOWNLOADING) {
                val amount = TextView(this)
                texts.addView(amount)
                downloadJob = lifecycleScope.launch {
                    while (true) {
                        val bytes = (TrafficStats.getUidRxBytes(Process.myUid()) - RomMManager.downloadStartRxBytes)
                            .coerceAtLeast(0)
                        amount.text = getString(R.string.romm_step_downloaded, Formatter.formatShortFileSize(this@RomMSettingsActivity, bytes))
                        delay(DOWNLOAD_POLL_MS)
                    }
                }
            }
            row.addView(texts, LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f))
            steps.addView(row)
        }
    }

    private fun setUpSync() {
        findViewById<MaterialSwitch>(R.id.romm_sync_saves).apply {
            isChecked = prefs.syncSaves
            setOnCheckedChangeListener { _, checked -> prefs.syncSaves = checked }
        }
        val states = RomMManager.host.supportsSaveStates
        findViewById<View>(R.id.romm_sync_states_description).isVisible = states
        findViewById<MaterialSwitch>(R.id.romm_sync_states).apply {
            isVisible = states
            isChecked = prefs.syncStates
            setOnCheckedChangeListener { _, checked -> prefs.syncStates = checked }
        }
        showPending()
        findViewById<Button>(R.id.romm_sync_now).setOnClickListener {
            lifecycleScope.launch {
                withContext(Dispatchers.IO) { RomMSaveSync.catchUp() }
                showPending()
            }
        }
    }

    private fun showPending() {
        val pending = RomMSaveSync.pendingCount()
        findViewById<TextView>(R.id.romm_sync_pending).text = getString(R.string.romm_sync_pending, pending)
        findViewById<Button>(R.id.romm_sync_now).isEnabled = prefs.hasCredentials && pending > 0
        val last = prefs.lastSyncStatus
        findViewById<TextView>(R.id.romm_sync_last).apply {
            isVisible = last.isNotEmpty()
            text = getString(R.string.romm_sync_last, last)
        }
    }

    private fun setUpStreamingStats() {
        val setting = RomMManager.host.streamingStats ?: return
        findViewById<View>(R.id.romm_streaming_stats_description).isVisible = true
        findViewById<MaterialSwitch>(R.id.romm_streaming_stats).apply {
            isVisible = true
            isChecked = setting.enabled
            setOnCheckedChangeListener { _, checked -> setting.enabled = checked }
        }
    }

    private fun setUpCache() {
        setUpStreamingStats()
        findViewById<MaterialSwitch>(R.id.romm_record_trace).apply {
            isChecked = prefs.recordTrace
            setOnCheckedChangeListener { _, checked -> prefs.recordTrace = checked }
        }
        val ram = findViewById<ChipGroup>(R.id.romm_ram_choices)
        for (gb in CacheSettings.RAM_CHOICES_GB) {
            ram.addView(choiceChip(ram, getString(R.string.romm_cache_gb, gb), gb, gb == prefs.ramCacheGb))
        }
        ram.setOnCheckedStateChangeListener { group, ids ->
            ids.firstOrNull()?.let { id ->
                val gb = group.findViewById<Chip>(id).tag as Int
                if (gb != prefs.ramCacheGb) {
                    prefs.ramCacheGb = gb
                    RomMManager.cacheSettingsChanged()
                }
            }
        }

        val storage = findViewById<ChipGroup>(R.id.romm_storage_choices)
        val customLayout = findViewById<TextInputLayout>(R.id.romm_storage_custom_layout)
        val custom = findViewById<TextInputEditText>(R.id.romm_storage_custom)
        val chosen = prefs.storageCacheGb
        val isCustom = chosen !in CacheSettings.STORAGE_CHOICES_GB
        for (gb in CacheSettings.STORAGE_CHOICES_GB) {
            storage.addView(choiceChip(storage, getString(R.string.romm_cache_gb, gb), gb, gb == chosen))
        }
        storage.addView(choiceChip(storage, getString(R.string.romm_cache_custom), CUSTOM, isCustom))
        customLayout.isVisible = isCustom
        if (isCustom) custom.setText(chosen.toString())
        storage.setOnCheckedStateChangeListener { group, ids ->
            val tag = ids.firstOrNull()?.let { group.findViewById<Chip>(it).tag as Int } ?: return@setOnCheckedStateChangeListener
            customLayout.isVisible = tag == CUSTOM
            if (tag == CUSTOM) {
                if (custom.text.isNullOrEmpty()) custom.setText(prefs.storageCacheGb.toString())
                custom.requestFocus()
            } else {
                setStorageCacheGb(tag)
            }
        }
        custom.doAfterTextChanged { text ->
            val gb = CacheSettings.parseStorageGb(text?.toString() ?: "")
            customLayout.error = if (gb == null) getString(R.string.romm_cache_custom_invalid) else null
            if (gb != null && customLayout.isVisible) setStorageCacheGb(gb)
        }

        showLocations()
        findViewById<Button>(R.id.romm_storage_clear).setOnClickListener { button ->
            button.isEnabled = false
            lifecycleScope.launch {
                val cleared = withContext(Dispatchers.IO) { RomMManager.clearStorageCache() }
                button.isEnabled = true
                Toast.makeText(
                    this@RomMSettingsActivity,
                    if (cleared) R.string.romm_storage_cleared else R.string.romm_storage_clear_failed,
                    Toast.LENGTH_SHORT,
                ).show()
            }
        }
    }

    private fun setStorageCacheGb(gb: Int) {
        if (gb == prefs.storageCacheGb) return
        prefs.storageCacheGb = gb
        RomMManager.cacheSettingsChanged()
    }

    private fun showLocations() {
        val group = findViewById<RadioGroup>(R.id.romm_storage_locations)
        val locations = StorageLocations.list(this)
        findViewById<View>(R.id.romm_storage_none).isVisible = locations.isEmpty()
        findViewById<View>(R.id.romm_storage_missing).isVisible =
            StorageLocations.isMissing(prefs.storageLocation, locations.map { it.path })
        val chosen = prefs.storageLocation ?: locations.firstOrNull()?.path
        group.removeAllViews()
        for (location in locations) {
            group.addView(
                RadioButton(this).apply {
                    id = View.generateViewId()
                    text = getString(
                        R.string.romm_storage_location_entry,
                        location.label,
                        Formatter.formatShortFileSize(this@RomMSettingsActivity, location.freeBytes),
                    )
                    tag = location.path
                    isChecked = location.path == chosen
                }
            )
        }
        group.setOnCheckedChangeListener { radios, id ->
            val path = radios.findViewById<RadioButton>(id)?.tag as String? ?: return@setOnCheckedChangeListener
            if (path != prefs.storageLocation) {
                prefs.storageLocation = path
                RomMManager.cacheSettingsChanged()
            }
        }
    }

    private fun choiceChip(group: ChipGroup, label: String, value: Int, checked: Boolean) =
        (layoutInflater.inflate(R.layout.romm_choice_chip, group, false) as Chip).apply {
            id = View.generateViewId()
            text = label
            tag = value
            isCheckable = true
            isChecked = checked
        }

    private fun dp(value: Int): Int = (value * resources.displayMetrics.density).toInt()

    companion object {
        private const val PROGRESS_MAX = 1000
        private const val DOWNLOAD_POLL_MS = 500L
        private const val CUSTOM = -1

        @JvmStatic
        fun launch(context: Context) = context.startActivity(Intent(context, RomMSettingsActivity::class.java))
    }
}
