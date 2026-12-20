// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm

import android.app.ActivityManager
import android.content.Context
import android.net.TrafficStats
import android.os.Process
import android.util.Base64
import android.util.Log
import io.github.theprismsystem.romm.sync.RomMApiClient
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext
import kotlinx.serialization.builtins.MapSerializer
import kotlinx.serialization.builtins.serializer
import kotlinx.serialization.json.Json
import java.io.File
import java.security.KeyStore
import java.security.cert.X509Certificate

/**
 * Owns the RomM-On-Demand engine and the RomM library as the host sees it: which `romm://` paths
 * exist, which RomM ROM each local game belongs to, and the connection state shown in settings.
 */
object RomMManager {
    private const val TAG = "RomM"
    private const val LINE_LENGTH = 64
    private const val SCAN_POLL_MS = 500L
    private const val CACHE_SETTLE_MS = 1_000L
    private const val CACHE_RETRY_MS = 5_000L
    private const val LAUNCH_POLL_MS = 500L

    val scope = CoroutineScope(SupervisorJob() + Dispatchers.IO)

    private val cacheApplier = CacheApplier(scope, CACHE_SETTLE_MS, CACHE_RETRY_MS, ::applyCacheSettings)

    private val launchWatcher = LaunchWatcher(
        scope,
        LAUNCH_POLL_MS,
        { RomMNative.launchProgress()?.let(LaunchSample::of) },
        { prefs.launchSize(it) },
        { fileId, bytes -> prefs.setLaunchSize(fileId, bytes) },
    )

    /** Set while a streamed game loads its data after being started; null otherwise. */
    val launchProgress: StateFlow<LaunchProgress?> = launchWatcher.progress

    /** Whether the streamed game waits for its data. */
    val streamWait: StateFlow<StreamWait> = launchWatcher.wait

    private val _status = MutableStateFlow<RomMStatus>(RomMStatus.NotConfigured)
    val status: StateFlow<RomMStatus> = _status

    /** Set while the host's game list reads RomM games it hasn't cached; null otherwise. */
    private val _scan = MutableStateFlow<LibraryScan?>(null)
    val scan: StateFlow<LibraryScan?> = _scan

    @Volatile private var tabsByFolder: Map<String, String> = emptyMap()
    @Volatile private var libraryPlatformIds: List<Long> = emptyList()
    @Volatile private var cachedRomMPaths: Set<String> = emptySet()
    private var scanJob: Job? = null // guarded by this

    private val engineLock = Mutex()
    private val json = Json { ignoreUnknownKeys = true }
    private val linksSerializer = MapSerializer(String.serializer(), RomMGameLink.serializer())
    private val tabsSerializer = MapSerializer(String.serializer(), String.serializer())

    private lateinit var appContext: Context
    lateinit var host: RomMHost
        private set
    @Volatile private var engineReady = false
    @Volatile private var connected = false

    /** Every file of the library, updates and DLC included. */
    @Volatile var files: List<RomMFile> = emptyList()
        private set

    /** The files the host can play as games: supported names outside update and DLC folders. */
    @Volatile var catalog: List<RomMFile> = emptyList()
        private set

    @Volatile private var links: Map<String, RomMGameLink> = emptyMap()

    /** The stored listing is in the host's user directory, which may not be set up right away. */
    private val storedLibrary = LoadWhenReady({ host.directoriesReady() }, ::loadStoredLibrary)

    /** Completed once app startup has created the engine; a launcher can boot a game before that. */
    private val engineStarted = CompletableDeferred<Unit>()

    /** Run once the engine exists, before connecting (the save sync's catch-up). */
    @Volatile var onEngineStarted: suspend () -> Unit = {}

    val prefs: RomMPrefs by lazy { RomMPrefs(appContext) }

    val context: Context get() = appContext

    val isInitialized: Boolean get() = ::host.isInitialized

    fun initialize(context: Context, host: RomMHost) {
        synchronized(this) {
            if (isInitialized) return
            appContext = context.applicationContext
            this.host = host
        }
        scope.launch {
            host.awaitDirectories()
            try {
                ensureLibraryLoaded()
                initializeEngine()
            } finally {
                engineStarted.complete(Unit)
            }
            launch { onEngineStarted() } // uploads that a game shouldn't wait for
            if (prefs.hasCredentials && connect() &&
                CatalogAge.isStale(prefs.lastCatalogSync, System.currentTimeMillis())
            ) {
                refreshLibrary()
            }
        }
    }

    fun rommDirectory(): File = File(host.userDirectory(), "RomM").apply { mkdirs() }

    /**
     * The `romm://` paths the game list should scan. Loads the stored listing first, so a rescan
     * that runs before RomM connects doesn't drop (and later re-stream) every RomM game.
     */
    fun gamePaths(): List<String> {
        ensureLibraryLoaded()
        return catalog.map { it.path }
    }

    fun isConnected(): Boolean = connected

    fun fileForPath(path: String): RomMFile? {
        val id = RomMPaths.fileId(path) ?: return null
        ensureLibraryLoaded()
        return files.firstOrNull { it.fileId == id }
    }

    /** The host's tab for a file's platform; null until the server's platforms have been listed once. */
    fun tabOf(file: RomMFile): String? {
        ensureLibraryLoaded()
        return tabsByFolder[file.platformSlug]
    }

    /** The other files of a RomM ROM, such as its updates and DLC. */
    fun filesOfRom(romId: Long): List<RomMFile> {
        ensureLibraryLoaded()
        return files.filter { it.romId == romId }
    }

    /** The RomM ROM a local or RomM game with this key (game ID, title ID) belongs to. */
    fun linkForKey(key: String): RomMGameLink? {
        ensureLibraryLoaded()
        return links[key]
    }

    /** The link of the game at [path]: its own, if several ROMs share its key, else its key's. */
    fun linkFor(path: String, key: String?): RomMGameLink? = linkForKey(path) ?: key?.let(::linkForKey)

    /** The links of the other versions of a game under the same RomM ROM, by their keys. */
    fun otherVersions(romId: Long, key: String): Map<String, RomMGameLink> {
        ensureLibraryLoaded()
        return links.filter { (other, link) -> link.romId == romId && other != key && '/' !in other }
    }

    /** The RomM ROM id for a game: its own file's ROM, else the ROM its key is linked to. */
    fun romIdFor(path: String, key: String?): Long? =
        fileForPath(path)?.romId ?: linkFor(path, key)?.romId

    /** RomM ROM id for each catalog file id, for building links. */
    fun romIdsByFileId(): Map<Long, Long> = files.associate { it.fileId to it.romId }

    /**
     * Called with what the host's game list holds after a scan: the `romm://` paths it has read, and
     * the game links worked out from it, by the games' keys, and by path for local games that need
     * their own ([RomMGameList.linksOfLocalGames]).
     */
    fun onGamesScanned(rommPaths: Set<String>, newLinks: Map<String, RomMGameLink>) {
        cachedRomMPaths = rommPaths
        if (files.isEmpty() || newLinks == links) return
        links = newLinks
        runCatching {
            File(rommDirectory(), "game-links.json")
                .writeAtomically(json.encodeToString(linksSerializer, newLinks).toByteArray())
        }
    }

    // The suspend functions below make blocking network calls and are called from the UI, so each
    // one moves to Dispatchers.IO itself.

    /** Signs in with new credentials, replacing any previous connection. */
    suspend fun signIn(credentials: RomMCredentials): Boolean = withContext(Dispatchers.IO) {
        prefs.credentials = credentials
        connectLocked(synchronize = true, freshSignIn = true)
    }

    suspend fun signOut() = withContext(Dispatchers.IO) {
        engineLock.withLock {
            if (engineReady) {
                RomMNative.disconnect()
                RomMNative.forgetConnection()
            }
            connected = false
            prefs.credentials = null
            _status.value = RomMStatus.NotConfigured
        }
    }

    /** Connects with the stored credentials, unless already connected, and loads the library listing. */
    suspend fun connect(): Boolean = withContext(Dispatchers.IO) { connectLocked(synchronize = false) }

    /**
     * [synchronize]: download the library list even if the engine has one from an earlier session,
     * reconnecting if already connected; otherwise an existing connection is kept.
     * [freshSignIn]: credentials the server rejects are forgotten, so the sign-in form returns.
     */
    private suspend fun connectLocked(synchronize: Boolean, freshSignIn: Boolean = false): Boolean {
        val credentials = engineLock.withLock {
            if (connected && !synchronize) return true
            connectEngine(synchronize, freshSignIn) ?: return false
        }
        // Reading a large library takes seconds. A game that waits for the connection goes first.
        engineLock.withLock { if (connected) readLibrary(credentials, synchronize) }
        return true
    }

    /** Returns the credentials that worked, or null. */
    private fun connectEngine(synchronize: Boolean, freshSignIn: Boolean): RomMCredentials? {
        val stored = prefs.credentials
        if (stored == null || !engineReady) {
            _status.value = RomMStatus.NotConfigured
            return null
        }

        _status.value = RomMStatus.SigningIn
        val credentials = overHttpsIfPossible(stored)
        if (connected) {
            RomMNative.disconnect()
            connected = false
        }
        applyEngineSettings()

        val session = RomMNative.configureSession(
            credentials.server, credentials.username, credentials.password, credentials.allowHttp
        )
        if (session != RomMNative.OK) {
            val message = RomMNative.resultString(session)
            Log.e(TAG, "Signing in failed: $message")
            if (freshSignIn) prefs.credentials = null
            _status.value = RomMStatus.Failed(message, signInRejected = true)
            return null
        }

        startDownload()
        val result = RomMNative.connect(synchronize)
        if (result != RomMNative.OK) {
            val message = RomMNative.resultString(result)
            Log.e(TAG, "Connecting failed: $message")
            _status.value = RomMStatus.Failed(message)
            return null
        }

        connected = true
        if (synchronize) prefs.lastCatalogSync = System.currentTimeMillis()
        return credentials
    }

    private suspend fun readLibrary(credentials: RomMCredentials, synchronized: Boolean) {
        runCatching { RomMApiClient(credentials).listPlatforms() }
            .onSuccess {
                tabsByFolder = RomMPlatforms.tabsByFolder(it, host.tabsBySlug)
                storeTabs()
                libraryPlatformIds = RomMPlatforms.libraryPlatformIds(it, host.tabsBySlug.keys)
            }
            .onFailure { Log.w(TAG, "Listing platforms failed: ${it.message}") }
        if (files.isEmpty() || prefs.storedListing != currentListing()) refreshListing()
        markScanPending()
        _status.value = RomMStatus.Connected(catalog.size)
        requestRescan()
        scope.launch { RomMCovers.refresh(credentials, libraryPlatformIds, relist = synchronized) }
    }

    /**
     * The credentials with an https:// address when the server offers HTTPS. The engine switches to
     * HTTPS by itself, but covers and save sync use the stored address, password included.
     */
    private fun overHttpsIfPossible(credentials: RomMCredentials): RomMCredentials {
        if (!credentials.server.startsWith("http://")) return credentials
        val step = RomMServer.nextStep(credentials.server, probe(credentials.server))
        if (step !is RomMServer.Step.SignIn) return credentials
        return credentials.copy(server = step.url, allowHttp = false).also { prefs.credentials = it }
    }

    /**
     * Connects if needed; used right before booting a RomM game. A library refresh holds the engine's
     * lock for as long as it takes, and a connected engine streams meanwhile, so don't wait for it.
     */
    suspend fun ensureConnected(): Boolean {
        engineStarted.await()
        if (connected) return true
        return connect()
    }

    /** Fetches the latest catalog from the server. */
    suspend fun refreshLibrary(): Boolean = withContext(Dispatchers.IO) {
        if (!connected) return@withContext connectLocked(synchronize = true)
        val refreshed = engineLock.withLock {
            startDownload()
            var outcome = RomMNative.refreshCatalog(false)
            if (outcome[0] == RomMNative.OK && outcome[1] == 0) {
                // Publication waits for open files to close; try once more with the staged copy.
                outcome = RomMNative.refreshCatalog(true)
            }
            if (outcome[0] != RomMNative.OK) {
                _status.value = RomMStatus.Failed(RomMNative.resultString(outcome[0]))
                return@withLock false
            }
            if (outcome[1] == 1) prefs.lastCatalogSync = System.currentTimeMillis()
            refreshListing()
            markScanPending()
            _status.value = RomMStatus.Connected(catalog.size)
            true
        }
        if (refreshed) {
            requestRescan()
            prefs.credentials?.let { scope.launch { RomMCovers.refresh(it, libraryPlatformIds, relist = true) } }
        }
        refreshed
    }

    /** The player changed a cache setting; the engine takes it once they stop changing them. */
    fun cacheSettingsChanged() = cacheApplier.changed()

    /**
     * Gives the engine the cache settings; false while a game is reading from RomM. It keeps its
     * previous settings when it can't use these.
     */
    private suspend fun applyCacheSettings(): Boolean = withContext(Dispatchers.IO) {
        engineLock.withLock {
            // Connecting applies them otherwise.
            !connected || applyEngineSettings() != RomMNative.ERROR_INVALID_STATE
        }
    }

    /** Deletes the storage cache; blocking. */
    fun clearStorageCache(): Boolean {
        if (!engineReady) return false
        val result = RomMNative.clearStorageCache()
        if (result != RomMNative.OK) Log.w(TAG, "Clearing the storage cache failed: ${RomMNative.resultString(result)}")
        return result == RomMNative.OK
    }

    /** Returns the protocol probe status, or a negative result code on failure. */
    fun probe(server: String): Int {
        val (result, status) = RomMNative.probeProtocol(server).let { it[0] to it[1] }
        return if (result == RomMNative.OK) status else -result
    }

    fun engineStats(): String? = if (connected) RomMNative.stats() else null

    /** Streams the RomM game that is about to boot, and follows it until it stops. */
    fun startStreaming(path: String) {
        startTrace(path)
        val fileId = RomMPaths.fileId(path) ?: return
        RomMNative.prefetchFile(fileId)
        launchWatcher.begin(path, fileId)
    }

    /** The game has stopped. */
    fun stopStreaming(path: String) {
        if (RomMPaths.isRomMPath(path) && engineReady) RomMNative.endGame()
        launchWatcher.end(path)
        stopTrace(path)
    }

    @Volatile private var recordedPath: String? = null

    /** Records the session of the RomM game that is starting, if the player turned that on. */
    private fun startTrace(path: String) {
        if (!prefs.recordTrace) return
        val files = appContext.getExternalFilesDir(null) ?: return
        val result = RomMNative.startTrace(TraceFiles.next(File(files, TraceFiles.FOLDER), System.currentTimeMillis()).path)
        if (result == RomMNative.OK) recordedPath = path
        else Log.w(TAG, "Recording the session failed: ${RomMNative.resultString(result)}")
    }

    /** Ends the recording of the game that has stopped. */
    private fun stopTrace(path: String) {
        if (recordedPath != path) return
        recordedPath = null
        RomMNative.stopTrace()
    }

    private fun initializeEngine() {
        if (engineReady) return
        val stateDir = File(rommDirectory(), "engine").apply { mkdirs() }
        val result = RomMNative.initialize(stateDir.path, host.platformsJson)
        if (result != RomMNative.OK) {
            Log.e(TAG, "Engine creation failed: ${RomMNative.resultString(result)}")
            _status.value = RomMStatus.Failed(RomMNative.resultString(result))
            return
        }
        val caResult = RomMNative.setCaBundle(trustedCertificatesPem())
        if (caResult != RomMNative.OK) Log.e(TAG, "CA bundle rejected: ${RomMNative.resultString(caResult)}")
        engineReady = true
        pushKnownSizes()
    }

    /** The host's tuning with the RAM and storage cache the player chose; returns the engine's result. */
    private fun applyEngineSettings(): Int {
        val locations = StorageLocations.list(appContext).map { it.path }
        val settings = CacheSettings.engineJson(
            prefs.ramCacheGb,
            prefs.storageCacheGb,
            CacheSettings.storageDir(prefs.storageLocation, locations),
            host.engineTuningJson,
            CacheSettings.memoryReserveMib(deviceMemory()),
        )
        val result = RomMNative.setSettings(settings)
        if (result != RomMNative.OK) Log.w(TAG, "Settings not applied: ${RomMNative.resultString(result)}")
        return result
    }

    private fun deviceMemory(): Long {
        val info = ActivityManager.MemoryInfo()
        appContext.getSystemService(ActivityManager::class.java).getMemoryInfo(info)
        return info.totalMem
    }

    private fun refreshListing() {
        val listing = RomMNative.listFiles() ?: return
        val parsed = runCatching { RomMCatalog.parse(listing) }
            .onFailure { Log.e(TAG, "Unreadable catalog listing: ${it.message}") }
            .getOrNull() ?: return
        setFiles(parsed)
        prefs.storedListing = null
        runCatching { File(rommDirectory(), "catalog.json").writeAtomically(RomMCatalog.encode(parsed).toByteArray()) }
            .onSuccess { prefs.storedListing = currentListing() }
        pushKnownSizes()
    }

    /** The engine's list only changes when it's downloaded, which other platforms also lead to. */
    private fun currentListing() = "${prefs.lastCatalogSync} ${libraryPlatformIds.sorted()}"

    private fun storeTabs() {
        runCatching {
            File(rommDirectory(), "platform-tabs.json")
                .writeAtomically(json.encodeToString(tabsSerializer, tabsByFolder).toByteArray())
        }
    }

    private fun setFiles(all: List<RomMFile>) {
        files = all
        catalog = RomMCatalog.games(all, host::isSupportedFileName)
    }

    private fun pushKnownSizes() {
        val known = files
        RomMNative.setKnownFiles(known.map { it.path }.toTypedArray(), known.map { it.sizeBytes }.toLongArray())
    }

    /** The last listing and game links, so RomM games stay listed while offline. */
    private fun ensureLibraryLoaded() = storedLibrary.ensure()

    private fun loadStoredLibrary() {
        runCatching {
            val stored = File(rommDirectory(), "catalog.json")
            if (stored.exists()) setFiles(RomMCatalog.parse(stored.readText()))
        }
        runCatching {
            val stored = File(rommDirectory(), "game-links.json")
            if (stored.exists()) links = json.decodeFromString(linksSerializer, stored.readText())
        }
        runCatching {
            val stored = File(rommDirectory(), "platform-tabs.json")
            if (stored.exists() && tabsByFolder.isEmpty()) {
                tabsByFolder = json.decodeFromString(tabsSerializer, stored.readText())
            }
        }
        if (engineReady) pushKnownSizes()
        if (prefs.hasCredentials && _status.value == RomMStatus.NotConfigured) _status.value = RomMStatus.SigningIn
    }

    /** The app's received-bytes counter when the current library download started. */
    @Volatile var downloadStartRxBytes = 0L
        private set

    private fun startDownload() {
        downloadStartRxBytes = TrafficStats.getUidRxBytes(Process.myUid())
        _status.value = RomMStatus.DownloadingList
    }

    /** Shows the game-details step as pending until the rescan requested next picks it up. */
    private fun markScanPending() {
        val counter = ScanCounter.forScan(catalog, cachedRomMPaths, tabsByFolder)
        _scan.value = if (counter.total > 0) counter.record(LongArray(0)) else null
    }

    /** The host's game list started reading games; counts the RomM games it reads until [onScanFinished]. */
    fun onScanStarted() = synchronized(this) {
        scanJob?.cancel()
        scanJob = scope.launch {
            try {
                host.awaitDirectories()
                ensureLibraryLoaded()
                val counter = ScanCounter.forScan(catalog, cachedRomMPaths, tabsByFolder)
                if (counter.total == 0) return@launch
                RomMNative.takeOpenedFileIds() // opens before this scan don't count
                while (isActive) {
                    _scan.value = counter.record(RomMNative.takeOpenedFileIds())
                    delay(SCAN_POLL_MS)
                }
            } finally {
                _scan.value = null
            }
        }
    }

    fun onScanFinished() = synchronized(this) {
        scanJob?.cancel()
        scanJob = null
    }

    private suspend fun requestRescan() = withContext(Dispatchers.Main) { host.requestLibraryRescan() }

    /** System and user-installed CA certificates as PEM, for the engine's TLS verification. */
    private fun trustedCertificatesPem(): String {
        val store = KeyStore.getInstance("AndroidCAStore").apply { load(null) }
        val pem = StringBuilder()
        for (alias in store.aliases()) {
            val certificate = store.getCertificate(alias) as? X509Certificate ?: continue
            val body = Base64.encodeToString(certificate.encoded, Base64.NO_WRAP)
            pem.append("-----BEGIN CERTIFICATE-----\n")
            body.chunked(LINE_LENGTH).forEach { pem.append(it).append('\n') }
            pem.append("-----END CERTIFICATE-----\n")
        }
        return pem.toString()
    }
}
