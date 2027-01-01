#ifndef ROMM_ROMM_H
#define ROMM_ROMM_H

#include <stdint.h>
#include <stddef.h>

#if defined(_WIN32) && defined(ROMM_SHARED)
#if defined(ROMM_BUILDING_LIBRARY)
#define ROMM_API __declspec(dllexport)
#else
#define ROMM_API __declspec(dllimport)
#endif
#elif defined(__GNUC__) || defined(__clang__)
#define ROMM_API __attribute__((visibility("default")))
#else
#define ROMM_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define ROMM_ABI_VERSION 1u

typedef struct romm_engine romm_engine_t;
typedef uint64_t romm_file_id_t;
typedef uint64_t romm_handle_t;
typedef int32_t romm_result_t;

enum {
    ROMM_OK = 0,
    ROMM_ERROR_INVALID_ARGUMENT = 1,
    ROMM_ERROR_INVALID_STATE = 2,
    ROMM_ERROR_NOT_FOUND = 3,
    ROMM_ERROR_AUTHENTICATION = 4,
    ROMM_ERROR_NETWORK = 5,
    ROMM_ERROR_CONTENT_UNAVAILABLE = 6,
    ROMM_ERROR_REMOTE_CHANGED = 7,
    ROMM_ERROR_INTEGRITY = 8,
    ROMM_ERROR_CANCELLED = 9,
    ROMM_ERROR_STORAGE = 10,
    ROMM_ERROR_INTERNAL = 11,
    ROMM_ERROR_BUFFER_TOO_SMALL = 12,
    ROMM_ERROR_INVALID_HANDLE = 13,
    ROMM_ERROR_PROTOCOL = 14
};

/* NULL platforms_json exposes all platforms; [] exposes none.
 * Caller owns the engine. Destroy only after all calls have returned.
 * All paths and strings are UTF-8. No C++ exceptions cross this API. */
ROMM_API romm_result_t romm_engine_create(const char* directory, const char* platforms_json,
                                          romm_engine_t** out);
ROMM_API void romm_engine_destroy(romm_engine_t* engine);
/* configure, configure_session and forget_connection return ROMM_ERROR_INVALID_STATE while the
 * engine is connected. connect returns it when there is no saved or session connection. */
ROMM_API romm_result_t romm_engine_configure(romm_engine_t* engine, const char* server,
                                             const char* username, const char* password,
                                             int allow_http);
/* Authenticate and copy host-managed credentials into memory without writing
 * them to the vault. Requires a disconnected engine. Session credentials take
 * precedence over saved credentials until configure, forget, or destruction.
 * Disconnect retains the session profile for reconnect. Forget removes both
 * session and saved credentials. */
ROMM_API romm_result_t romm_engine_configure_session(romm_engine_t* engine, const char* server,
                                                     const char* username, const char* password,
                                                     int allow_http);
ROMM_API romm_result_t romm_engine_has_connection(romm_engine_t* engine, int* out);
ROMM_API romm_result_t romm_engine_forget_connection(romm_engine_t* engine);
ROMM_API romm_result_t romm_engine_connect(romm_engine_t* engine, int synchronize);
ROMM_API romm_result_t romm_engine_disconnect(romm_engine_t* engine);
/* Refresh metadata; published is zero if publication must wait for idle handles.
 * Set reuse_staged to retry publication without downloading the catalog again. */
ROMM_API romm_result_t romm_engine_refresh_catalog(romm_engine_t* engine, int reuse_staged,
                                                   int* published);
/* Statistics JSON uses the same caller-owned buffer contract as list_files. */
ROMM_API romm_result_t romm_engine_stats(romm_engine_t* engine, char* buffer, size_t capacity,
                                         size_t* required);
ROMM_API romm_result_t romm_engine_test_connection(romm_engine_t* engine);
/* JSON array of visible ROM-backed file metadata. Firmware is excluded.
 * Required includes terminating NUL.
 * Query with NULL buffer and zero capacity, then allocate and retry. */
ROMM_API romm_result_t romm_engine_list_files(romm_engine_t* engine, char* buffer, size_t capacity,
                                              size_t* required);
/* A handle lasts until it is closed or the engine disconnects. After a disconnect, a handle from
 * before it returns ROMM_ERROR_INVALID_STATE, and ROMM_ERROR_INVALID_HANDLE once connected again.
 */
ROMM_API romm_result_t romm_engine_open_file(romm_engine_t* engine, romm_file_id_t id,
                                             romm_handle_t* out);
ROMM_API romm_result_t romm_engine_read_at(romm_engine_t* engine, romm_handle_t handle,
                                           uint64_t offset, void* buffer, size_t size,
                                           size_t* count);
/* A read of this handle that waits for the server on another thread ends with
 * ROMM_ERROR_CANCELLED, within about a second. */
ROMM_API romm_result_t romm_engine_close_file(romm_engine_t* engine, romm_handle_t handle);
/* Marks the file about to be played: while it is open, the whole file downloads in the
 * background from the moment it opens. Each call replaces the previous call's file, which keeps
 * downloading while it is open. The mark lasts until then or until the engine disconnects.
 * Returns ROMM_ERROR_NOT_FOUND for a file that isn't in the catalog. */
ROMM_API romm_result_t romm_engine_prefetch_file(romm_engine_t* engine, romm_file_id_t id);
/* JSON counters for one file: its bytes in memory and in storage, downloads and requests, whether
 * its background download is running, and the caches' totals. The counters are zero for a file that
 * wasn't read. Same buffer protocol as romm_engine_stats. */
ROMM_API romm_result_t romm_engine_file_stats(romm_engine_t* engine, romm_file_id_t id,
                                              char* buffer, size_t capacity, size_t* required);
/* Records reads, downloads, storage use and the host's slow frames to a file, for finding out where
 * a game waits. Replaces the file, ends a recording that is running, and stops by itself at
 * 256 MiB. It holds numbers only: no file names, server address or account. */
ROMM_API romm_result_t romm_engine_start_trace(romm_engine_t* engine, const char* path);
ROMM_API romm_result_t romm_engine_stop_trace(romm_engine_t* engine);
/* Adds a frame that just ended and took too long to the recording. Does nothing without one. */
ROMM_API romm_result_t romm_engine_trace_frame(romm_engine_t* engine, uint64_t nanoseconds);
/* Deletes what the storage cache holds: the romm-cache-v1 folder under the cache.disk.path setting,
 * and nothing else there. Works whether or not the engine is connected. Returns ROMM_ERROR_STORAGE
 * when the drive doesn't allow all of it. */
ROMM_API romm_result_t romm_engine_clear_disk_cache(romm_engine_t* engine);

/* Protocol discovery results. */
typedef int32_t romm_protocol_status_t;

enum {
    ROMM_PROTOCOL_HTTPS_AVAILABLE = 0,
    ROMM_PROTOCOL_HTTP_APPROVAL_REQUIRED = 1,
    ROMM_PROTOCOL_CERTIFICATE_FAILURE = 2,
    ROMM_PROTOCOL_UNAVAILABLE = 3
};

/* Discover the transport without transmitting credentials.
 * A successful call returns the discovery outcome in status. */
ROMM_API romm_result_t romm_engine_probe_protocol(const char* server,
                                                  romm_protocol_status_t* status);

/* Retrieve normalized settings as JSON.
 * Required includes the terminating NUL. */
ROMM_API romm_result_t romm_engine_get_settings(romm_engine_t* engine, char* buffer,
                                                size_t capacity, size_t* required);

/* Merge supplied settings into current configuration.
 * Changes are persisted. A connected engine applies them at once, which empties the RAM cache,
 * while no file is open or downloading in the background and the catalog isn't refreshing;
 * otherwise it returns ROMM_ERROR_INVALID_STATE. On an error the previous settings stay in use.
 * A new cache.disk.path, or an empty one, deletes the storage cache at the previous path. */
ROMM_API romm_result_t romm_engine_set_settings(romm_engine_t* engine, const char* settings_json);

/* Restore and persist default settings, under the same conditions as romm_engine_set_settings. */
ROMM_API romm_result_t romm_engine_reset_settings(romm_engine_t* engine);

#ifdef __ANDROID__
/* Supply the application's trusted CA certificates as PEM before connecting.
 * The engine copies the bundle; no platform trust-store fallback is used.
 * Certificate and hostname verification remain mandatory. */
ROMM_API romm_result_t romm_android_set_ca_bundle(const char* pem, size_t length);
#endif

/* JSON array of all visible streamable content, including firmware.
 * Uses the same buffer protocol and file handles as list_files.
 * Firmware entries have category "firmware" and no associated rom_id. */
ROMM_API romm_result_t romm_engine_list_content(romm_engine_t* engine,
                                                char* buffer, size_t capacity,
                                                size_t* required);

/* Returns the supported native ABI version. */
ROMM_API uint32_t romm_abi_version(void);

/* Returns an immutable, library-owned version string. */
ROMM_API const char* romm_version_string(void);

/* Returns an immutable description of a result code. */
ROMM_API const char* romm_result_string(romm_result_t result);

#ifdef __cplusplus
}
#endif

#endif
