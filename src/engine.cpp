#include "romm/romm.h"
#include "virtual_library.hpp"
#include "disk_cache.hpp"
#include "catalog_sync.hpp"
#include "connection.hpp"
#include "settings.hpp"
#include "storage.hpp"
#include <cstring>
#include <shared_mutex>
#include <limits>
using namespace romm;
struct romm_engine {
    std::filesystem::path root;
    Settings settings;
    Catalog::Platforms platforms;
    ConnectionManager connection;
    std::optional<ConnectionProfile> session_profile;
    std::shared_mutex gate;
    std::mutex refresh_gate;
    std::mutex lifecycle_gate;
    std::atomic_bool disconnecting{false};
    std::filesystem::path catalog_path;
    std::filesystem::path staged_path;
    // Folder names visible in the staged catalog; guarded like staged_path.
    Catalog::Platforms staged_platforms;
    // Folder names the library shows; set with it.
    Catalog::Platforms visible;
    // Declared before the streaming parts, which add to it.
    Trace trace;
    std::unique_ptr<RomMApi> api;
    std::unique_ptr<RequestScheduler> scheduler;
    // Declared before the cache so that it outlives it.
    std::unique_ptr<DiskCache> disk;
    std::unique_ptr<BlockCache> cache;
    std::unique_ptr<ProgressiveDownloader> downloader;
    std::unique_ptr<VirtualLibrary> library;
    explicit romm_engine(std::filesystem::path p)
        : root(std::move(p)), settings(SettingsStore(root / "config.json").load()),
          connection(root / "security") {}
    ~romm_engine() {
        if (scheduler)
            scheduler->shutdown();
        if (!staged_path.empty()) {
            std::error_code ec;
            std::filesystem::remove_all(staged_path, ec);
        }
    }
};
#if defined(__SWITCH__) && defined(ROMM_SWITCH_VALIDATOR_DIAGNOSTICS)

static thread_local const char* switch_connect_stage = "Not started";

extern "C" const char* romm_switch_connect_stage() noexcept {
    return switch_connect_stage;
}

extern "C" void romm_switch_reset_sqlite_error() noexcept;

#define ROMM_CONNECT_STAGE(value) (switch_connect_stage = value)

#else

#define ROMM_CONNECT_STAGE(value) ((void)0)

#endif

namespace {
struct PlatformFilter {
    PlatformIds ids;
    Catalog::Platforms visible; // std::nullopt: every folder
};
// Resolves the configured platforms against the server's platform list: the platforms to download,
// and the folder names to show, so that "ngc" also matches a GameCube library stored under "gc".
PlatformFilter platform_filter(const Catalog::Platforms& wanted, const Settings& platforms) {
    if (!wanted)
        return {};
    auto selection = select_platforms(platforms, *wanted);
    auto visible = *wanted;
    visible.insert(selection.folders.begin(), selection.folders.end());
    return {std::move(selection.ids), std::move(visible)};
}
struct StateError {};
struct ProtocolError {};
template <class F> romm_result_t protect(F f) noexcept {
    try {
        f();
        return ROMM_OK;
    } catch (const StateError&) {
        return ROMM_ERROR_INVALID_STATE;
    } catch (const ProtocolError&) {
        return ROMM_ERROR_PROTOCOL;
    } catch (const InvalidHandle&) {
        return ROMM_ERROR_INVALID_HANDLE;
    } catch (const StreamError& e) {
        switch (e.code) {
        case StreamCode::network:
            return ROMM_ERROR_NETWORK;
        case StreamCode::authentication:
            return ROMM_ERROR_AUTHENTICATION;
        case StreamCode::unavailable:
            return ROMM_ERROR_CONTENT_UNAVAILABLE;
        case StreamCode::changed:
            return ROMM_ERROR_REMOTE_CHANGED;
        case StreamCode::integrity:
            return ROMM_ERROR_INTEGRITY;
        case StreamCode::cancelled:
            return ROMM_ERROR_CANCELLED;
        case StreamCode::protocol:
            return ROMM_ERROR_PROTOCOL;
        }
    } catch (const HttpCancelled&) {
        return ROMM_ERROR_CANCELLED;
    } catch (const AuthenticationError&) {
        return ROMM_ERROR_AUTHENTICATION;
    } catch (const HttpProtocolError&) {
        return ROMM_ERROR_PROTOCOL;
    } catch (const HttpError&) {
        return ROMM_ERROR_NETWORK;
    } catch (const std::invalid_argument&) {
        return ROMM_ERROR_INVALID_ARGUMENT;
    } catch (const std::out_of_range&) {
        return ROMM_ERROR_NOT_FOUND;
    } catch (const std::filesystem::filesystem_error&) {
        return ROMM_ERROR_STORAGE;
    } catch (const nlohmann::json::exception&) {
        return ROMM_ERROR_INVALID_ARGUMENT;
    } catch (...) {
        return ROMM_ERROR_INTERNAL;
    }
    return ROMM_ERROR_INTERNAL;
}
// Returns a JSON text through a buffer of the caller's: `make` builds the JSON.
template <class F>
romm_result_t json_result(char* buffer, size_t capacity, size_t* required, F make) noexcept {
    if (!required || (!buffer && capacity))
        return ROMM_ERROR_INVALID_ARGUMENT;
    *required = 0;
    bool small = false;
    const auto result = protect([&] {
        const std::string json = make().dump();
        *required = json.size() + 1;
        small = !buffer || capacity < *required;
        if (!small)
            std::memcpy(buffer, json.c_str(), *required);
    });
    return result == ROMM_OK && small ? ROMM_ERROR_BUFFER_TOO_SMALL : result;
}
// The directory that holds the storage cache, spelled the same way however the host wrote it, or
// an empty path without one.
std::filesystem::path stored_cache_path(const Settings& settings) {
    const auto path = settings.at("cache").at("disk").at("path").get<std::string>();
    return path.empty() ? std::filesystem::path()
                        : (std::filesystem::u8path(path) / "").lexically_normal();
}
size_t mib(const Settings& s, const char* k) {
    auto n = s.at(k).get<uint64_t>();
    if (n > std::numeric_limits<size_t>::max() / 1048576)
        throw std::invalid_argument("Cache size overflow");
    return static_cast<size_t>(n) * 1048576;
}
long milliseconds(double s) {
    const double ms = s * 1000.0;
    if (!(ms >= 0.0 && ms < static_cast<double>(std::numeric_limits<long>::max())))
        throw std::invalid_argument("Timeout overflow");
    return std::max(1L, static_cast<long>(ms));
}
void require_connected(romm_engine_t* e) {
    if (e->disconnecting.load())
        throw HttpCancelled("Engine disconnecting");
    if (!e->library)
        throw StateError{};
}
// Adds one of the host's reads to the recording, if there is one.
class RecordedRead {
    Trace& trace_;
    const bool on_;
    const Trace::Clock::time_point started_;
    Trace::Record record_;
    VirtualLibrary::ReadInfo info_;

  public:
    RecordedRead(Trace& trace, uint64_t offset, size_t size)
        : trace_(trace), on_(trace.on()), started_(on_ ? Trace::Clock::now() : Trace::Clock::time_point{}) {
        record_.offset = offset;
        record_.size = static_cast<uint32_t>(size);
        record_.detail = Trace::error;
    }
    ~RecordedRead() {
        if (!on_ || !info_.file)
            return;
        const auto ended = Trace::Clock::now();
        record_.detail |= info_.source;
        trace_.file(info_.file, info_.file_size);
        trace_.add(record_, info_.file, started_, ended);
    }
    VirtualLibrary::ReadInfo* info() {
        return on_ ? &info_ : nullptr;
    }
    void succeeded() {
        record_.detail = 0;
    }
};
// The parts that stream files, built from the settings.
struct Streaming {
    std::unique_ptr<RequestScheduler> scheduler;
    std::unique_ptr<DiskCache> disk;
    std::unique_ptr<BlockCache> cache;
    std::unique_ptr<ProgressiveDownloader> downloader;
    std::unique_ptr<VirtualLibrary> library;
};
Streaming make_streaming(const Settings& settings, RomMApi& api, Catalog& catalog,
                         const Catalog::Platforms& visible, Trace& trace,
                         const std::filesystem::path& root) {
    Streaming out;
    auto& s = settings.at("cache");
    auto workers = s.at("background_workers").get<unsigned>();
    ROMM_CONNECT_STAGE("Create request scheduler");
    out.scheduler =
        std::make_unique<RequestScheduler>(s.at("foreground_slots").get<unsigned>(), workers);
    HttpOptions options;
    options.connect_timeout_ms = milliseconds(s.at("timeout").at(0).get<double>());
    options.transfer_timeout_ms = milliseconds(s.at("timeout").at(1).get<double>());
    ROMM_CONNECT_STAGE("Create storage cache");
    const auto stored = stored_cache_path(settings);
    if (!stored.empty())
        out.disk = std::make_unique<DiskCache>(stored, mib(s.at("disk"), "max_size_mib"),
                                               block_size_bytes(settings), DiskCache::FreeSpace{},
                                               DiskCache::reserve_default,
                                               DiskCache::pending_default, &trace);
    ROMM_CONNECT_STAGE("Create block cache");
    out.cache = std::make_unique<BlockCache>(
        api, *out.scheduler, block_size_bytes(settings), mib(s, "max_size_mib"),
        s.at("retry_attempts").get<unsigned>(), s.at("retry_delay").get<double>(), options,
        out.disk.get(), &trace);
    if (const auto reserve = mib(s, "memory_reserve_mib"))
        out.cache->keep_free(reserve);
    auto& a = s.at("read_ahead");
    ROMM_CONNECT_STAGE("Create progressive downloader");
    out.downloader = std::make_unique<ProgressiveDownloader>(
        *out.cache, s.at("initial_buffer_blocks").get<size_t>(), workers, a.at("enabled").get<bool>(),
        a.at("maximum_blocks").get<size_t>(), a.at("maximum_cache_fraction").get<double>());
    ROMM_CONNECT_STAGE("Construct virtual library");
    out.library = std::make_unique<VirtualLibrary>(catalog, *out.cache, *out.downloader,
                                                   s.at("progressive"), visible, root / "launch", &api);
    return out;
}
// Publishes the streaming parts; the library last, as it marks the engine connected.
void start_streaming(romm_engine& e, Streaming s) {
    e.scheduler = std::move(s.scheduler);
    e.disk = std::move(s.disk);
    e.cache = std::move(s.cache);
    e.downloader = std::move(s.downloader);
    e.library = std::move(s.library);
}
// Stops and drops the streaming parts; the API session stays.
void stop_streaming(romm_engine& e) {
    e.scheduler->shutdown();
    e.library->shutdown();
    e.library.reset();
    e.downloader.reset();
    e.cache.reset();
    e.disk.reset();
    e.scheduler.reset();
}
// Saves new settings and, while connected, rebuilds the streaming parts with them. On an error
// the engine goes on with the settings it had.
void change_settings(romm_engine& e, const std::function<Settings(const Settings&)>& change) {
    std::lock_guard<std::mutex> lifecycle(e.lifecycle_gate);
    std::unique_lock<std::mutex> refresh(e.refresh_gate, std::try_to_lock);
    if (!refresh.owns_lock())
        throw StateError{};
    auto busy = [&] { return e.library && (!e.library->idle() || !e.downloader->idle()); };
    {
        std::shared_lock<std::shared_mutex> lock(e.gate);
        if (busy())
            throw StateError{};
    }
    // Other calls hold the gate only briefly, except for one that waits for the server.
    std::unique_lock<std::shared_mutex> lock(e.gate, std::try_to_lock);
    for (int i = 0; !lock.owns_lock() && i < 100; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        (void)lock.try_lock();
    }
    if (!lock.owns_lock() || busy())
        throw StateError{};

    const auto settings = normalize_settings(change(e.settings));
    const auto save = [&] { SettingsStore(e.root / "config.json").save(settings); };
    const auto old_path = stored_cache_path(e.settings);

    if (!e.library) {
        save();
    } else {
        const auto played = e.library->played();
        const auto restart = [&](const Settings& with) {
            Catalog catalog(e.catalog_path);
            start_streaming(e, make_streaming(with, *e.api, catalog, e.visible, e.trace, e.root));
            e.library->keep_played(played);
        };
        stop_streaming(e);
        try {
            restart(settings);
            save();
        } catch (...) {
            if (e.library)
                stop_streaming(e);
            try {
                restart(e.settings);
            } catch (...) {
                e.api.reset(); // disconnected
            }
            throw;
        }
    }
    e.settings = settings;
    if (!old_path.empty() && old_path != stored_cache_path(e.settings))
        DiskCache::erase_directory(old_path);
}
} // namespace
extern "C" {

ROMM_API romm_result_t romm_engine_configure_session(romm_engine_t* e, const char* server,
                                                     const char* user, const char* password,
                                                     int allow_http) {
    if (!e || !server || !user || !password)
        return ROMM_ERROR_INVALID_ARGUMENT;
    return protect([&] {
        std::lock_guard<std::mutex> lifecycle(e->lifecycle_gate);
        std::unique_lock<std::shared_mutex> lock(e->gate);
        if (e->library)
            throw StateError{};
        const auto resolved = resolve_protocol(server);
        const bool approved = allow_http && resolved.status == ProtocolStatus::HttpApprovalRequired;
        if (resolved.status != ProtocolStatus::HttpsAvailable && !approved)
            throw ProtocolError{};
        RomMApi candidate(resolved.server, user, password, {}, approved);
        candidate.authenticate();
        e->session_profile =
            ConnectionProfile{candidate.server(), candidate.username(), password, approved};
    });
}

romm_result_t romm_engine_probe_protocol(const char* server, romm_protocol_status_t* status) {
    if (!server || !*server || !status)
        return ROMM_ERROR_INVALID_ARGUMENT;

    *status = ROMM_PROTOCOL_UNAVAILABLE;

    return protect([&] {
        const auto result = resolve_protocol(server);

        switch (result.status) {
        case ProtocolStatus::HttpsAvailable:
            *status = ROMM_PROTOCOL_HTTPS_AVAILABLE;
            break;

        case ProtocolStatus::HttpApprovalRequired:
            *status = ROMM_PROTOCOL_HTTP_APPROVAL_REQUIRED;
            break;

        case ProtocolStatus::CertificateFailure:
            *status = ROMM_PROTOCOL_CERTIFICATE_FAILURE;
            break;

        case ProtocolStatus::Unavailable:
            *status = ROMM_PROTOCOL_UNAVAILABLE;
            break;
        }
    });
}

romm_result_t romm_engine_get_settings(romm_engine_t* e, char* buffer, size_t capacity,
                                       size_t* required) {
    if (!e)
        return ROMM_ERROR_INVALID_ARGUMENT;

    return json_result(buffer, capacity, required, [&] {
        std::shared_lock<std::shared_mutex> lock(e->gate);
        return e->settings;
    });
}

romm_result_t romm_engine_set_settings(romm_engine_t* e, const char* settings_json) {
    if (!e || !settings_json)
        return ROMM_ERROR_INVALID_ARGUMENT;

    return protect([&] {
        const auto updates = Settings::parse(settings_json);

        if (!updates.is_object())
            throw std::invalid_argument("Settings object required");

        change_settings(*e, [&](Settings settings) {
            settings.update(updates, true);
            return settings;
        });
    });
}

romm_result_t romm_engine_reset_settings(romm_engine_t* e) {
    if (!e)
        return ROMM_ERROR_INVALID_ARGUMENT;

    return protect([&] { change_settings(*e, [](const Settings&) { return default_settings(); }); });
}

romm_result_t romm_engine_clear_disk_cache(romm_engine_t* e) {
    if (!e)
        return ROMM_ERROR_INVALID_ARGUMENT;

    return protect([&] {
        std::shared_lock<std::shared_mutex> lock(e->gate);

        const auto path = stored_cache_path(e->settings);

        if (!path.empty() && !(e->disk ? e->disk->clear() : DiskCache::erase_directory(path)))
            throw std::filesystem::filesystem_error(
                "Unable to delete the storage cache", path,
                std::make_error_code(std::errc::permission_denied));
    });
}

romm_result_t romm_engine_create(const char* directory, const char* platforms_json,
                                 romm_engine_t** out) {
    if (!directory || !*directory || !out)
        return ROMM_ERROR_INVALID_ARGUMENT;
    *out = nullptr;
    return protect([&] {
        auto e = std::make_unique<romm_engine>(std::filesystem::u8path(directory));
        if (platforms_json) {
            auto p = Settings::parse(platforms_json);
            if (!p.is_array())
                throw std::invalid_argument("Platform array required");
            e->platforms.emplace();
            for (auto& v : p)
                e->platforms->insert(v.get<std::string>());
        }
        *out = e.release();
    });
}
void romm_engine_destroy(romm_engine_t* e) {
    delete e;
}
romm_result_t romm_engine_configure(romm_engine_t* e, const char* server, const char* user,
                                    const char* password, int allow_http) {
    if (!e || !server || !user || !password)
        return ROMM_ERROR_INVALID_ARGUMENT;
    return protect([&] {
        std::lock_guard<std::mutex> lifecycle(e->lifecycle_gate);
        std::unique_lock<std::shared_mutex> lock(e->gate);
        if (e->library)
            throw StateError{};
        auto r = e->connection.configure({server, user, password, allow_http != 0});
        if (r.status != ProtocolStatus::HttpsAvailable &&
            !(allow_http && r.status == ProtocolStatus::HttpApprovalRequired))
            throw ProtocolError{};
        e->session_profile.reset();
    });
}
romm_result_t romm_engine_has_connection(romm_engine_t* e, int* out) {
    if (!e || !out)
        return ROMM_ERROR_INVALID_ARGUMENT;
    return protect([&] {
        std::shared_lock<std::shared_mutex> lock(e->gate);
        *out = e->session_profile.has_value() || e->connection.has_saved_connection();
    });
}
romm_result_t romm_engine_forget_connection(romm_engine_t* e) {
    if (!e)
        return ROMM_ERROR_INVALID_ARGUMENT;
    return protect([&] {
        std::lock_guard<std::mutex> lifecycle(e->lifecycle_gate);
        std::unique_lock<std::shared_mutex> lock(e->gate);
        if (e->library)
            throw StateError{};
        e->connection.forget();
        e->session_profile.reset();
    });
}


romm_result_t romm_engine_connect(romm_engine_t* e, int synchronize) {
    if (!e)
        return ROMM_ERROR_INVALID_ARGUMENT;
#if defined(__SWITCH__) && defined(ROMM_SWITCH_VALIDATOR_DIAGNOSTICS)
    romm_switch_reset_sqlite_error();
#endif
    return protect([&] {
        ROMM_CONNECT_STAGE("Acquire lifecycle lock");
        std::lock_guard<std::mutex> lifecycle(e->lifecycle_gate);
        ROMM_CONNECT_STAGE("Acquire engine lock");
        std::unique_lock<std::shared_mutex> lock(e->gate);
        if (e->library)
            throw StateError{};
        if (!e->session_profile && !e->connection.has_saved_connection())
            throw StateError{};
        ROMM_CONNECT_STAGE("Create API session");
        auto api = e->session_profile ? std::make_unique<RomMApi>(e->session_profile->server,
                                                                  e->session_profile->username,
                                                                  e->session_profile->password,
                                                                  RomMApi::Transport{},
                                                                  e->session_profile->allow_http)
                                      : e->connection.open();
        ROMM_CONNECT_STAGE("Authenticate");
        const auto platforms = api->authenticate();
        api->log_in();
        ROMM_CONNECT_STAGE("Prepare state directory");
        std::filesystem::create_directories(e->root);
        ROMM_CONNECT_STAGE("Calculate catalog identity");
        e->catalog_path = e->root / ("catalog-" + catalog_identity(*api) + ".db");
        ROMM_CONNECT_STAGE("Recover catalog replacement");
        recover_file_replacement(e->catalog_path);
        ROMM_CONNECT_STAGE("Open SQLite catalog");
        Catalog catalog(e->catalog_path);
        ROMM_CONNECT_STAGE("Initialize SQLite schema");
        catalog.initialize();
        ROMM_CONNECT_STAGE("Resolve platforms");
        auto filter = platform_filter(e->platforms, platforms);
        ROMM_CONNECT_STAGE("Synchronize catalog");
        if (synchronize || !catalog.get_info("last_sync") || !holds_platforms(catalog, filter.ids))
            synchronize_catalog(catalog, *api, e->settings["catalog"]["page_size"].get<uint64_t>(),
                                filter.ids, platforms);
        ROMM_CONNECT_STAGE("Verify catalog identity");
        if (catalog.get_info("identity") != std::optional<std::string>(catalog_identity(*api)))
            throw StateError{};
        auto streaming = make_streaming(e->settings, *api, catalog, filter.visible, e->trace,
                                        e->root);
        ROMM_CONNECT_STAGE("Publish connected engine");
        e->api = std::move(api);
        e->visible = std::move(filter.visible);
        ROMM_CONNECT_STAGE("Complete connection");
        start_streaming(*e, std::move(streaming));
    });
}

#undef ROMM_CONNECT_STAGE

romm_result_t romm_engine_disconnect(romm_engine_t* e) {
    if (!e)
        return ROMM_ERROR_INVALID_ARGUMENT;
    return protect([&] {
        std::lock_guard<std::mutex> lifecycle(e->lifecycle_gate);
        e->disconnecting.store(true);

        struct Reset {
            std::atomic_bool& flag;
            ~Reset() {
                flag.store(false);
            }
        } reset{e->disconnecting};

        {
            std::shared_lock<std::shared_mutex> lock(e->gate);
            if (e->api)
                e->api->cancel();
            if (e->scheduler)
                e->scheduler->shutdown();
        }

        std::lock_guard<std::mutex> refresh(e->refresh_gate);
        std::unique_lock<std::shared_mutex> lock(e->gate);
        if (!e->library)
            return;
        if (!e->staged_path.empty()) {
            std::filesystem::remove_all(e->staged_path);
            e->staged_path.clear();
        }
        stop_streaming(*e);
        e->api.reset();
    });
}
romm_result_t romm_engine_refresh_catalog(romm_engine_t* e, int reuse_staged, int* published) {
    if (!e || !published)
        return ROMM_ERROR_INVALID_ARGUMENT;
    *published = 0;
    return protect([&] {
        std::lock_guard<std::mutex> refresh(e->refresh_gate);
        std::shared_lock<std::shared_mutex> read_lock(e->gate);
        require_connected(e);
        if (!reuse_staged && !e->staged_path.empty()) {
            std::filesystem::remove_all(e->staged_path);
            e->staged_path.clear();
        }
        if (e->staged_path.empty()) {
            auto base = e->root / ("refresh-" + catalog_identity(*e->api));
            // Avoid staging directory collisions.
            for (unsigned i = 0;; ++i) {
                auto candidate = base;
                candidate += std::to_string(i);
                if (std::filesystem::create_directory(candidate)) {
                    e->staged_path = candidate;
                    break;
                }
                if (i == 10000)
                    throw std::runtime_error("Cannot allocate staging directory");
            }
            try {
                Catalog staged(e->staged_path / "catalog.db");
                staged.initialize();
                const auto platforms = e->api->get_platforms();
                auto filter = platform_filter(e->platforms, platforms);
                const Catalog current(e->catalog_path);
                synchronize_catalog(staged, *e->api,
                                    e->settings["catalog"]["page_size"].get<uint64_t>(),
                                    filter.ids, platforms, &current);
                e->staged_platforms = std::move(filter.visible);
            } catch (...) {
                std::error_code ec;
                std::filesystem::remove_all(e->staged_path, ec);
                e->staged_path.clear();
                throw;
            }
        }
        read_lock.unlock();
        std::unique_lock<std::shared_mutex> write_lock(e->gate, std::try_to_lock);
        if (!write_lock.owns_lock())
            return;
        require_connected(e);
        if (e->staged_path.empty())
            return;
        std::unique_ptr<VirtualLibrary> candidate;
        {
            Catalog staged(e->staged_path / "catalog.db");
            candidate = std::make_unique<VirtualLibrary>(staged, *e->cache, *e->downloader,
                                                         e->settings["cache"]["progressive"],
                                                         e->staged_platforms, e->root / "launch",
                                                         e->api.get());
        }
        bool same = candidate->list_files() == e->library->list_files();
        if (!same && (!e->library->idle() || !e->downloader->idle()))
            return;
        if (!same)
            e->cache->clear();
        replace_file(e->staged_path / "catalog.db", e->catalog_path);
        e->visible = e->staged_platforms;
        if (!same) {
            candidate->keep_played(e->library->played());
            e->library = std::move(candidate);
        }
        std::error_code ec;
        std::filesystem::remove_all(e->staged_path, ec);
        e->staged_path.clear();
        *published = 1;
    });
}
romm_result_t romm_engine_stats(romm_engine_t* e, char* buffer, size_t capacity, size_t* required) {
    if (!e)
        return ROMM_ERROR_INVALID_ARGUMENT;
    return json_result(buffer, capacity, required, [&] {
        std::shared_lock<std::shared_mutex> lock(e->gate);
        require_connected(e);
        return e->cache->snapshot();
    });
}
romm_result_t romm_engine_file_stats(romm_engine_t* e, romm_file_id_t id, char* buffer,
                                     size_t capacity, size_t* required) {
    if (!e)
        return ROMM_ERROR_INVALID_ARGUMENT;
    return json_result(buffer, capacity, required, [&] {
        std::shared_lock<std::shared_mutex> lock(e->gate);
        require_connected(e);
        auto stats = e->cache->file_stats(id);
        stats["downloading"] = e->downloader->downloading(id);
        return stats;
    });
}
romm_result_t romm_engine_test_connection(romm_engine_t* e) {
    if (!e)
        return ROMM_ERROR_INVALID_ARGUMENT;
    return protect([&] {
        std::shared_lock<std::shared_mutex> lock(e->gate);
        if (e->api)
            e->api->authenticate();
        else if (e->session_profile) {
            const auto& p = *e->session_profile;
            RomMApi candidate(p.server, p.username, p.password, {}, p.allow_http);
            candidate.authenticate();
        } else {
            if (!e->connection.has_saved_connection())
                throw StateError{};
            e->connection.connect();
        }
    });
}
static romm_result_t list_content(romm_engine_t* e, char* buffer, size_t capacity,
                                  size_t* required, bool include_firmware) {
    if (!e)
        return ROMM_ERROR_INVALID_ARGUMENT;
    return json_result(buffer, capacity, required, [&] {
        std::shared_lock<std::shared_mutex> lock(e->gate);
        require_connected(e);
        return e->library->list_files(include_firmware);
    });
}
romm_result_t romm_engine_list_files(romm_engine_t* e, char* buffer,
                                     size_t capacity, size_t* required) {
    return list_content(e, buffer, capacity, required, false);
}

romm_result_t romm_engine_list_content(romm_engine_t* e, char* buffer,
                                       size_t capacity, size_t* required) {
    return list_content(e, buffer, capacity, required, true);
}

romm_result_t romm_engine_open_file(romm_engine_t* e, romm_file_id_t id, romm_handle_t* out) {
    if (!e || !out)
        return ROMM_ERROR_INVALID_ARGUMENT;
    return protect([&] {
        std::shared_lock<std::shared_mutex> lock(e->gate);
        require_connected(e);
        *out = e->library->open_file(id);
    });
}
romm_result_t romm_engine_read_at(romm_engine_t* e, romm_handle_t h, uint64_t offset, void* buffer,
                                  size_t size, size_t* count) {
    if (!e || !count || (!buffer && size))
        return ROMM_ERROR_INVALID_ARGUMENT;
    *count = 0;
    return protect([&] {
        std::shared_lock<std::shared_mutex> lock(e->gate);
        require_connected(e);
        RecordedRead recorded(e->trace, offset, size);
        auto bytes = e->library->read_at(h, offset, size, recorded.info());
        if (!bytes.empty())
            std::memcpy(buffer, bytes.data(), bytes.size());
        *count = bytes.size();
        recorded.succeeded();
    });
}
romm_result_t romm_engine_start_trace(romm_engine_t* e, const char* path) {
    if (!e || !path || !*path)
        return ROMM_ERROR_INVALID_ARGUMENT;
    return protect([&] {
        std::shared_lock<std::shared_mutex> lock(e->gate);
        auto settings = e->settings;
        auto& disk = settings["cache"]["disk"]["path"];
        disk = !disk.get<std::string>().empty(); // whether there is one, not where
        e->trace.start(std::filesystem::u8path(path),
                       {{"engine", romm_version_string()}, {"settings", std::move(settings)}});
    });
}
romm_result_t romm_engine_stop_trace(romm_engine_t* e) {
    if (!e)
        return ROMM_ERROR_INVALID_ARGUMENT;
    return protect([&] { e->trace.stop(); });
}
romm_result_t romm_engine_trace_frame(romm_engine_t* e, uint64_t nanoseconds) {
    if (!e)
        return ROMM_ERROR_INVALID_ARGUMENT;
    if (!e->trace.on())
        return ROMM_OK;
    return protect([&] {
        Trace::Record r;
        r.kind = Trace::Kind::frame;
        const auto now = Trace::Clock::now();
        e->trace.add(r, 0, now - std::chrono::nanoseconds(nanoseconds), now);
    });
}
romm_result_t romm_engine_prefetch_file(romm_engine_t* e, romm_file_id_t id) {
    if (!e)
        return ROMM_ERROR_INVALID_ARGUMENT;
    return protect([&] {
        std::shared_lock<std::shared_mutex> lock(e->gate);
        require_connected(e);
        e->library->prefetch(id);
    });
}
romm_result_t romm_engine_close_file(romm_engine_t* e, romm_handle_t h) {
    if (!e)
        return ROMM_ERROR_INVALID_ARGUMENT;
    return protect([&] {
        std::shared_lock<std::shared_mutex> lock(e->gate);
        require_connected(e);
        e->library->close_file(h);
    });
}
}
