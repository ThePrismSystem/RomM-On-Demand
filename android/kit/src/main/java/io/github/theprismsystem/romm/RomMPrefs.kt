// SPDX-License-Identifier: GPL-2.0-or-later

package io.github.theprismsystem.romm

import android.content.Context
import android.content.SharedPreferences
import android.security.keystore.KeyGenParameterSpec
import android.security.keystore.KeyProperties
import android.util.Base64
import java.security.KeyStore
import javax.crypto.Cipher
import javax.crypto.KeyGenerator
import javax.crypto.SecretKey
import javax.crypto.spec.GCMParameterSpec

data class RomMCredentials(
    val server: String,
    val username: String,
    val password: String,
    val allowHttp: Boolean,
)

/** RomM settings, with the password encrypted by a key that never leaves the Android Keystore. */
class RomMPrefs(context: Context) {
    private val prefs: SharedPreferences =
        context.applicationContext.getSharedPreferences("romm", Context.MODE_PRIVATE)

    var credentials: RomMCredentials?
        get() {
            val server = prefs.getString(KEY_SERVER, null) ?: return null
            val username = prefs.getString(KEY_USERNAME, null) ?: return null
            val password = prefs.getString(KEY_PASSWORD, null)?.let(::decrypt) ?: return null
            return RomMCredentials(server, username, password, prefs.getBoolean(KEY_ALLOW_HTTP, false))
        }
        set(value) {
            prefs.edit().apply {
                if (value == null) {
                    remove(KEY_PASSWORD)
                } else {
                    putString(KEY_SERVER, value.server)
                    putString(KEY_USERNAME, value.username)
                    putString(KEY_PASSWORD, encrypt(value.password))
                    putBoolean(KEY_ALLOW_HTTP, value.allowHttp)
                }
            }.apply()
        }

    /** Whether a sign-in is stored; cheap enough for the main thread (nothing is decrypted). */
    val hasCredentials: Boolean get() = prefs.contains(KEY_PASSWORD)

    /** The server and username last entered, kept even after signing out, to prefill the form. */
    val lastServer: String get() = prefs.getString(KEY_SERVER, null) ?: ""
    val lastUsername: String get() = prefs.getString(KEY_USERNAME, null) ?: ""

    var syncSaves: Boolean
        get() = prefs.getBoolean(KEY_SYNC_SAVES, true)
        set(value) = prefs.edit().putBoolean(KEY_SYNC_SAVES, value).apply()

    var syncStates: Boolean
        get() = prefs.getBoolean(KEY_SYNC_STATES, true)
        set(value) = prefs.edit().putBoolean(KEY_SYNC_STATES, value).apply()

    /** Whether each streamed game's session is recorded, see [TraceFiles]. */
    var recordTrace: Boolean
        get() = prefs.getBoolean(KEY_RECORD_TRACE, false)
        set(value) = prefs.edit().putBoolean(KEY_RECORD_TRACE, value).apply()

    /** The RAM cache in GB, one of [CacheSettings.RAM_CHOICES_GB]; an older size in MiB carries over. */
    var ramCacheGb: Int
        get() = when {
            prefs.contains(KEY_RAM_GB) -> prefs.getInt(KEY_RAM_GB, CacheSettings.DEFAULT_RAM_GB)
            prefs.contains(KEY_CACHE_MIB) -> CacheSettings.ramGbFromMib(prefs.getInt(KEY_CACHE_MIB, 0))
            else -> CacheSettings.DEFAULT_RAM_GB
        }
        set(value) = prefs.edit().putInt(KEY_RAM_GB, value).remove(KEY_CACHE_MIB).apply()

    /** The storage cache in GB, 1 to 20. */
    var storageCacheGb: Int
        get() = prefs.getInt(KEY_STORAGE_GB, CacheSettings.DEFAULT_STORAGE_GB)
        set(value) = prefs.edit().putInt(KEY_STORAGE_GB, value).apply()

    /** The app folder on the chosen drive for the storage cache; null means the first (internal) one. */
    var storageLocation: String?
        get() = prefs.getString(KEY_STORAGE_LOCATION, null)
        set(value) = prefs.edit().putString(KEY_STORAGE_LOCATION, value).apply()

    var lastSyncStatus: String
        get() = prefs.getString(KEY_LAST_SYNC, null) ?: ""
        set(value) = prefs.edit().putString(KEY_LAST_SYNC, value).apply()

    /** When the app last downloaded the full library list, in epoch milliseconds; 0 if never. */
    var lastCatalogSync: Long
        get() = prefs.getLong(KEY_LAST_CATALOG_SYNC, 0)
        set(value) = prefs.edit().putLong(KEY_LAST_CATALOG_SYNC, value).apply()

    /** Which library list is stored, see [RomMManager]; null if none is. */
    var storedListing: String?
        get() = prefs.getString(KEY_STORED_LISTING, null)
        set(value) = prefs.edit().putString(KEY_STORED_LISTING, value).apply()

    /** How many bytes a game read the last time until it had loaded; null if that isn't known. */
    fun launchSize(fileId: Long): Long? = prefs.getLong(KEY_LAUNCH_SIZE + fileId, 0).takeIf { it > 0 }

    fun setLaunchSize(fileId: Long, bytes: Long) = prefs.edit().putLong(KEY_LAUNCH_SIZE + fileId, bytes).apply()

    private fun key(): SecretKey {
        val store = KeyStore.getInstance(KEYSTORE).apply { load(null) }
        (store.getKey(KEY_ALIAS, null) as? SecretKey)?.let { return it }
        val generator = KeyGenerator.getInstance(KeyProperties.KEY_ALGORITHM_AES, KEYSTORE)
        generator.init(
            KeyGenParameterSpec.Builder(KEY_ALIAS, KeyProperties.PURPOSE_ENCRYPT or KeyProperties.PURPOSE_DECRYPT)
                .setBlockModes(KeyProperties.BLOCK_MODE_GCM)
                .setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE)
                .build()
        )
        return generator.generateKey()
    }

    private fun encrypt(plain: String): String {
        val cipher = Cipher.getInstance(TRANSFORMATION).apply { init(Cipher.ENCRYPT_MODE, key()) }
        val sealed = cipher.iv + cipher.doFinal(plain.toByteArray(Charsets.UTF_8))
        return Base64.encodeToString(sealed, Base64.NO_WRAP)
    }

    private fun decrypt(encoded: String): String? = runCatching {
        val sealed = Base64.decode(encoded, Base64.NO_WRAP)
        val cipher = Cipher.getInstance(TRANSFORMATION)
        cipher.init(Cipher.DECRYPT_MODE, key(), GCMParameterSpec(GCM_TAG_BITS, sealed, 0, GCM_IV_BYTES))
        String(cipher.doFinal(sealed, GCM_IV_BYTES, sealed.size - GCM_IV_BYTES), Charsets.UTF_8)
    }.getOrNull()

    companion object {
        private const val KEYSTORE = "AndroidKeyStore"
        private const val KEY_ALIAS = "romm-credentials"
        private const val TRANSFORMATION = "AES/GCM/NoPadding"
        private const val GCM_IV_BYTES = 12
        private const val GCM_TAG_BITS = 128

        private const val KEY_SERVER = "server"
        private const val KEY_USERNAME = "username"
        private const val KEY_PASSWORD = "password"
        private const val KEY_ALLOW_HTTP = "allow_http"
        private const val KEY_SYNC_SAVES = "sync_saves"
        private const val KEY_SYNC_STATES = "sync_states"
        private const val KEY_CACHE_MIB = "cache_mib"
        private const val KEY_RAM_GB = "ram_cache_gb"
        private const val KEY_STORAGE_GB = "storage_cache_gb"
        private const val KEY_STORAGE_LOCATION = "storage_location"
        private const val KEY_RECORD_TRACE = "record_trace"
        private const val KEY_LAUNCH_SIZE = "launch_size_"
        private const val KEY_LAST_SYNC = "last_sync"
        private const val KEY_LAST_CATALOG_SYNC = "last_catalog_sync"
        private const val KEY_STORED_LISTING = "stored_listing"
    }
}
