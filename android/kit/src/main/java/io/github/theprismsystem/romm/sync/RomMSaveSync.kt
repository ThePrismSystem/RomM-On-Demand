// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm.sync

import android.os.Handler
import android.os.Looper
import android.util.Log
import android.widget.Toast
import androidx.fragment.app.FragmentManager
import io.github.theprismsystem.romm.R
import io.github.theprismsystem.romm.RomMManager
import io.github.theprismsystem.romm.RomMPaths
import io.github.theprismsystem.romm.sync.SyncStateStore.Companion.savesKey
import io.github.theprismsystem.romm.sync.SyncStateStore.Companion.stateKey
import io.github.theprismsystem.romm.writeAtomically
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.async
import kotlinx.coroutines.launch
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeoutOrNull
import java.io.File
import java.time.LocalDateTime
import java.time.format.DateTimeFormatter
import java.util.concurrent.ConcurrentHashMap

/** A screen the save picker can be shown on; null while there is none. */
fun interface SavePickerHost {
    fun fragmentManager(): FragmentManager?
}

/**
 * Moves a game's in-game saves and save states between the device and RomM: down before the game
 * boots, up after it exits. Nothing here ever stops a game from booting.
 */
object RomMSaveSync {
    private const val TAG = "RomM"
    private const val PULL_TIMEOUT_MS = 20_000L
    private const val HOLD_FRESH_MS = 60_000L
    private const val PICKER_TAG = "romm-save-picker"
    private const val MENU_REQUEST = "menu:"

    private val remembered = SyncStateStore({ File(RomMManager.rommDirectory(), "sync-state.json") }) { Log.w(TAG, it) }

    private val shelf = SaveShelf({ File(RomMManager.rommDirectory(), "shelved-saves") }, ::requireAdapter, remembered)

    /** One transfer at a time: an upload must not read a save while a download replaces it. */
    private val transfers = Mutex()
    private val menuGates = MenuGates()
    private val holds = BootHolds(System::currentTimeMillis, HOLD_FRESH_MS)

    /** RomM's lists for a game and what the picker offers from them (null: nothing to ask). */
    private class Prepared(
        val target: SaveTarget,
        val offer: SaveOffer?,
        val saves: List<RemoteAsset>,
        val states: List<RemoteAsset>,
    )

    private class PickerRequest(val offer: SaveOffer, val answer: CompletableDeferred<SaveSelection?>)

    // Keyed by request: the game's path before boot, MENU_REQUEST + path from the menu. Answers find
    // their request by key, so a picker recreated with its screen still reaches it.
    private val requests = ConcurrentHashMap<String, PickerRequest>()
    private val hosts = ConcurrentHashMap<String, SavePickerHost>()
    private val menuPickers = ConcurrentHashMap<String, Job>()

    @Volatile private var adapter: SaveAdapter? = null
    @Volatile private var lastUpload: Job? = null

    /** Turns save sync on for the host; call once at startup, before RomM connects. */
    fun install(adapter: SaveAdapter) {
        this.adapter = adapter
        RemoteSelection.emulator = adapter.emulator
        RomMManager.onEngineStarted = { catchUp() }
    }

    /**
     * Called on the main thread right before the host boots [path]. The game's RomM saves are
     * looked up first, before the boot starts. When RomM has saves the device hasn't seen,
     * the player picks what to use, on [host]. Returns false when boot can go ahead now; otherwise
     * [resume] runs on the main thread once the saves are in place, or after the time limits.
     */
    @JvmStatic
    fun holdBoot(path: String, host: SavePickerHost, resume: () -> Unit): Boolean {
        if (adapter == null || !RomMManager.prefs.hasCredentials) return false
        return when (holds.hold(path, resume)) {
            BootHolds.Hold.PROCEED -> {
                menuGates.close(path)
                false
            }
            BootHolds.Hold.WAIT -> {
                hosts[path] = host
                show(path)
                true
            }
            BootHolds.Hold.START -> {
                hosts[path] = host
                RomMManager.scope.launch {
                    try {
                        pullBeforeBoot(path)
                    } catch (e: Exception) {
                        report("Download", e)
                    } finally {
                        hosts.remove(path)
                        holds.finished(path)?.let { withContext(Dispatchers.Main) { it() } }
                    }
                }
                true
            }
        }
    }

    /** The picker's answer for [requestKey]; null when it was cancelled. */
    fun answer(requestKey: String, selection: SaveSelection?) {
        requests.remove(requestKey)?.answer?.complete(selection)
    }

    /** Whether the game's long-press menu offers the save picker. */
    fun canPick(path: String): Boolean {
        val prefs = RomMManager.prefs
        return prefs.hasCredentials && (prefs.syncSaves || syncsStates()) && adapter?.target(path) != null
    }

    /**
     * Opens the save picker from the game's long-press menu, listing everything RomM has. The job ends
     * once the player has chosen and the choice is in place, or when there is nothing to choose.
     */
    fun openPicker(path: String, host: SavePickerHost): Job {
        val key = MENU_REQUEST + path
        hosts[key] = host
        menuPickers[key]?.takeIf { it.isActive }?.let { open ->
            show(key)
            return open
        }
        toast(R.string.romm_saves_checking)
        return RomMManager.scope.launch {
            val prepared = runCatching { resolve(path)?.let { prepare(it, anytime = true) } }
                .onFailure { report("Download", it) }.getOrNull() ?: return@launch
            val offer = prepared.offer ?: return@launch toast(R.string.romm_saves_nothing)
            val selection = ask(key, offer)
            hosts.remove(key)
            if (selection == null) return@launch
            val gate = menuGates.open(path)
            runCatching { transfers.withLock { apply(prepared, selection, gate) } }
                .onSuccess { toast(R.string.romm_saves_applied) }
                .onFailure { report("Download", it) }
        }.also { menuPickers[key] = it }
    }

    private suspend fun pullBeforeBoot(path: String) {
        val gate = BootGate()
        val work = RomMManager.scope.async {
            // Before anything that waits for the network, so the game never starts with another's saves.
            val claimed = claim(path, gate)
            if (RomMPaths.isRomMPath(path)) {
                if (RomMManager.ensureConnected()) {
                    RomMManager.startStreaming(path)
                } else {
                    toast(R.string.romm_stream_unavailable)
                }
            }
            if (!claimed) claim(path, gate)
            val target = resolve(path) ?: return@async null
            remembered.markPending(target)
            runCatching {
                // Also waits for a version just picked from the menu to be in place.
                transfers.withLock {
                    val prepared = prepare(target, anytime = false)
                    if (prepared.offer == null) null.also { pullAutomatically(prepared, gate) } else prepared
                }
            }.onFailure { report("Download", it) }.getOrNull()
        }
        var asking: Prepared? = null
        val looked = withTimeoutOrNull(PULL_TIMEOUT_MS) { asking = work.await() } != null
        val offered = asking
        val offer = offered?.offer
        if (looked && offered != null && offer != null) {
            // Time spent in the picker doesn't count against the limit.
            val selection = ask(path, offer) ?: SaveSelection.NONE
            val applying = RomMManager.scope.async {
                runCatching { transfers.withLock { apply(offered, selection, gate) } }.onFailure { report("Download", it) }
            }
            if (withTimeoutOrNull(PULL_TIMEOUT_MS) { applying.await() } == null) {
                Log.w(TAG, "Applying the chosen saves timed out; booting with the device's saves")
            }
        }
        gate.close()
        menuGates.close(path)
        if (!looked) Log.w(TAG, "Save download timed out; booting with the device's saves")
    }

    /** Puts the game's own saves in place; false if the host doesn't know the game yet. */
    private fun claim(path: String, gate: BootGate): Boolean {
        val target = runCatching { adapter?.target(path) }.getOrNull() ?: return false
        runCatching { gate.write { shelf.claim(target) } }.onFailure { report("Putting the game's saves in place", it) }
        return true
    }

    private suspend fun ask(key: String, offer: SaveOffer): SaveSelection? {
        val request = PickerRequest(offer, CompletableDeferred())
        requests[key] = request
        withContext(Dispatchers.Main) { show(key) }
        return request.answer.await()
    }

    /** Shows [key]'s picker on its host's screen, unless there's no screen or it's already up. */
    private fun show(key: String) {
        val request = requests[key] ?: return
        val manager = hosts[key]?.fragmentManager() ?: return
        if (manager.isStateSaved || manager.isDestroyed || manager.findFragmentByTag(PICKER_TAG) != null) return
        RomMSavePickerDialog.newInstance(key, request.offer).show(manager, PICKER_TAG)
    }

    /** Runs on the emulation thread after the game has stopped; uploads in the background. */
    @JvmStatic
    fun afterExit(path: String) {
        RomMManager.stopStreaming(path)
        lastUpload = RomMManager.scope.launch {
            val target = resolve(path) ?: return@launch
            runCatching { transfers.withLock { push(target) } }
                .onSuccess { remembered.clearPending(target) }
                .onFailure { report("Upload", it) }
        }
    }

    /**
     * Waits up to [timeoutMs] for the upload that [afterExit] started, for a host whose process ends
     * with the game. An upload that doesn't make it is done by [catchUp] the next time. Blocking.
     */
    fun awaitUpload(timeoutMs: Long): Boolean =
        runBlocking { withTimeoutOrNull(timeoutMs) { lastUpload?.join() ?: Unit } } != null

    /** Uploads saves of games whose last session ended without an upload (killed, offline). */
    suspend fun catchUp() {
        for (target in remembered.read().pending) {
            runCatching { transfers.withLock { push(target) } }
                .onSuccess { remembered.clearPending(target) }
                .onFailure { Log.w(TAG, "Catch-up upload for ${target.key} failed: ${it.message}") }
        }
    }

    fun pendingCount(): Int = remembered.read().pending.size

    private fun syncsStates(): Boolean = RomMManager.prefs.syncStates && (adapter?.stateSlots ?: 0) > 0

    private fun resolve(path: String): SaveTarget? {
        val prefs = RomMManager.prefs
        if (prefs.credentials == null || (!prefs.syncSaves && !syncsStates())) return null
        return runCatching { adapter?.target(path) }.getOrNull()
    }

    private fun client(): RomMApiClient =
        RomMManager.prefs.credentials?.let(::RomMApiClient) ?: error("Not signed in to RomM")

    private fun requireAdapter(): SaveAdapter = adapter ?: error("Save sync isn't installed")

    private fun names(target: SaveTarget): GameNames {
        val others = RomMManager.otherVersions(target.romId, target.key)
        return GameNames(
            own = setOf(target.baseName, target.key),
            others = others.keys + others.values.map { it.fileName.substringBeforeLast('.') }.filter { it.isNotEmpty() },
        )
    }

    private fun allowed(target: SaveTarget): (String) -> Boolean =
        { name -> SaveSets.isSafeRelative(name) && requireAdapter().accepts(target, name) }

    private fun slots(): IntRange = adapter?.slotNumbers ?: IntRange.EMPTY

    private fun localSaveHash(target: SaveTarget): String? =
        shelf.entries(target).takeIf { it.isNotEmpty() }?.let { RomMHash.zipContents(it) }

    private fun localStateHash(target: SaveTarget, slot: Int): String? =
        shelf.state(target, slot)?.let { RomMHash.file(it) }

    /** RomM's lists for the game, and what the picker would offer from them. */
    private fun prepare(target: SaveTarget, anytime: Boolean): Prepared {
        shelf.load(target)
        val api = client()
        val prefs = RomMManager.prefs
        val saves = if (prefs.syncSaves) RemoteSelection.savesNewestFirst(api.listSaves(target.romId), names(target)) else emptyList()
        val states = if (syncsStates()) api.listStates(target.romId) else emptyList()
        val save = SetStatus(
            if (prefs.syncSaves) localSaveHash(target) else null, remembered.synced(savesKey(target)), remembered.declined(savesKey(target)),
        )
        val slots = if (!syncsStates()) emptyMap() else slots().associateWith { slot ->
            val key = stateKey(target, slot)
            SetStatus(localStateHash(target, slot), remembered.synced(key), remembered.declined(key))
        }
        val newestStates = RemoteSelection.newestStatesBySlot(states, target.key)
        return Prepared(target, SavePicker.offer(target.title, anytime, save, saves, slots, newestStates), saves, states)
    }

    /**
     * Carries out the player's choice. From the menu, only sections where a RomM version replaces the
     * device's copy change anything.
     */
    private fun apply(prepared: Prepared, selection: SaveSelection, gate: BootGate) {
        val api = client()
        val target = prepared.target
        val offer = prepared.offer ?: return
        shelf.load(target)

        if (offer.saves.isNotEmpty()) {
            val entries = shelf.entries(target)
            val localHash = entries.takeIf { it.isNotEmpty() }?.let { RomMHash.zipContents(it) }
            val chosen = selection.saveId?.let { id -> prepared.saves.firstOrNull { it.id == id } }
            val plan = SavePicker.plan(chosen, localHash, prepared.saves)
            val download = plan.download
            if (!offer.anytime || download != null) {
                if (plan.uploadLocalFirst) {
                    api.uploadSave(target.romId, requireAdapter().saveFileName(target), SaveArchive.write(entries))
                }
                record(savesKey(target), plan, download?.let { restoreSaves(target, it.id, gate) })
            }
        }

        for (state in offer.states) {
            val versions = RemoteSelection.statesInSlot(prepared.states, target.key, state.slot)
            val chosen = if (state.slot in selection.stateSlots) versions.firstOrNull { it.id == state.version.id } else null
            val bytes = shelf.state(target, state.slot)
            val plan = SavePicker.plan(chosen, bytes?.let { RomMHash.file(it) }, versions)
            val download = plan.download
            if (offer.anytime && download == null) continue
            if (plan.uploadLocalFirst && bytes != null) {
                api.uploadState(target.romId, requireAdapter().stateName(target, state.slot), bytes)
            }
            record(stateKey(target, state.slot), plan, download?.let { restoreState(target, state.slot, it.id, gate) })
        }
        RomMManager.prefs.lastSyncStatus = "${target.title} synced ${now()}"
    }

    /** Replaces the game's save with one of RomM's; returns its hash. Throws if it couldn't. */
    private fun restoreSaves(target: SaveTarget, id: Long, gate: BootGate): String {
        val entries = SaveArchive.read(client().downloadSave(id))
        writeBeforeBoot(gate) {
            shelf.change(target) {
                check(SaveSets.apply(shelf.root(target), shelf.members(target), entries, allowed(target))) {
                    "RomM's save doesn't fit this game"
                }
            }
        }
        Log.i(TAG, "Restored ${target.key} saves from RomM")
        return RomMHash.zipContents(entries)
    }

    private fun restoreState(target: SaveTarget, slot: Int, id: Long, gate: BootGate): String {
        val bytes = client().downloadState(id)
        writeBeforeBoot(gate) { shelf.change(target) { shelf.stateFile(target, slot)!!.writeAtomically(bytes) } }
        return RomMHash.file(bytes)
    }

    private fun writeBeforeBoot(gate: BootGate, action: () -> Unit) =
        check(gate.write(action)) { "The game started before its save arrived" }

    private fun record(key: String, plan: ChoicePlan, downloaded: String?) = remembered.update { state ->
        val synced = plan.syncedAfter ?: downloaded
        state.copy(
            synced = if (synced != null) state.synced + (key to synced) else state.synced,
            declined = plan.declined?.let { state.declined + (key to it) } ?: (state.declined - key),
        )
    }

    private fun turnedDown(key: String, remote: RemoteAsset?): Boolean =
        remote?.contentHash != null && remote.contentHash == remembered.declined(key)

    /** The automatic pull, for when there's nothing to ask; never takes a turned-down version. */
    private fun pullAutomatically(prepared: Prepared, gate: BootGate) {
        val target = prepared.target
        val prefs = RomMManager.prefs

        if (prefs.syncSaves) {
            val local = localSaveHash(target)
            val remote = prepared.saves.firstOrNull()
            val key = savesKey(target)
            when (SyncDecision.decide(local, remote?.contentHash, remembered.synced(key))) {
                SyncAction.DOWNLOAD -> if (!turnedDown(key, remote)) setSynced(key, restoreSaves(target, remote!!.id, gate))
                SyncAction.NOTHING -> local?.let { setSynced(key, it) }
                SyncAction.CONFLICT -> toast(R.string.romm_save_conflict)
                SyncAction.UPLOAD -> Unit
            }
        }

        if (syncsStates()) {
            val remote = RemoteSelection.newestStatesBySlot(prepared.states, target.key)
            for (slot in slots()) {
                val local = localStateHash(target, slot)
                val asset = remote[slot]
                val key = stateKey(target, slot)
                when (SyncDecision.decide(local, asset?.contentHash, remembered.synced(key))) {
                    SyncAction.DOWNLOAD -> if (!turnedDown(key, asset)) setSynced(key, restoreState(target, slot, asset!!.id, gate))
                    SyncAction.NOTHING -> local?.let { setSynced(key, it) }
                    else -> Unit
                }
            }
        }
    }

    private fun push(target: SaveTarget) {
        shelf.load(target)
        val api = client()
        val prefs = RomMManager.prefs
        var conflict = false

        if (prefs.syncSaves) {
            val entries = shelf.entries(target)
            val local = entries.takeIf { it.isNotEmpty() }?.let { RomMHash.zipContents(it) }
            val remote = RemoteSelection.savesNewestFirst(api.listSaves(target.romId), names(target)).firstOrNull()
            val key = savesKey(target)
            when (SyncDecision.decide(local, remote?.contentHash, remembered.synced(key))) {
                SyncAction.UPLOAD, SyncAction.CONFLICT -> {
                    conflict = conflict || (remote != null && remembered.synced(key) != remote.contentHash)
                    api.uploadSave(target.romId, requireAdapter().saveFileName(target), SaveArchive.write(entries))
                    setSynced(key, local!!)
                }
                SyncAction.NOTHING -> local?.let { setSynced(key, it) }
                SyncAction.DOWNLOAD -> Unit
            }
        }

        if (syncsStates()) {
            val remote = RemoteSelection.newestStatesBySlot(api.listStates(target.romId), target.key)
            for (slot in slots()) {
                val bytes = shelf.state(target, slot) ?: continue
                val local = RomMHash.file(bytes)
                val key = stateKey(target, slot)
                when (SyncDecision.decide(local, remote[slot]?.contentHash, remembered.synced(key))) {
                    SyncAction.UPLOAD, SyncAction.CONFLICT -> {
                        api.uploadState(target.romId, requireAdapter().stateName(target, slot), bytes)
                        setSynced(key, local)
                    }
                    SyncAction.NOTHING -> setSynced(key, local)
                    SyncAction.DOWNLOAD -> Unit
                }
            }
        }

        RomMManager.prefs.lastSyncStatus = "${target.title} synced ${now()}"
        if (conflict) toast(R.string.romm_save_conflict_kept_both)
    }

    private fun setSynced(key: String, hash: String) = remembered.update { it.copy(synced = it.synced + (key to hash)) }

    private fun report(what: String, error: Throwable) {
        Log.e(TAG, "$what of saves failed: ${error.message}")
        RomMManager.prefs.lastSyncStatus = "$what failed ${now()}: ${error.message}"
        toast(R.string.romm_sync_failed)
    }

    private fun now(): String = LocalDateTime.now().format(DateTimeFormatter.ofPattern("yyyy-MM-dd HH:mm"))

    private fun toast(message: Int) {
        Handler(Looper.getMainLooper()).post {
            Toast.makeText(RomMManager.context, message, Toast.LENGTH_LONG).show()
        }
    }
}
