
#if defined(__SWITCH__)
#include "switch_sqlite_probe.hpp"
#endif


#if defined(__SWITCH__) && defined(ROMM_SWITCH_VALIDATOR_DIAGNOSTICS)
extern "C" const char* romm_switch_connect_stage() noexcept;
extern "C" int romm_switch_sqlite_error() noexcept;
extern "C" const char* romm_switch_sqlite_operation() noexcept;
#endif

#include <romm/romm.h>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cstdint>
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>

namespace validator {
using json = nlohmann::json;
using Reporter = std::function<void(const std::string&)>;
constexpr size_t block = 1048576;
static void check(romm_result_t result) {
    if (result != ROMM_OK) throw std::runtime_error(romm_result_string(result));
}
static void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
class Session {
    romm_engine_t* engine = nullptr;
    Reporter report;
    void test(const std::string& name, const std::function<void()>& fn) {
        try { fn(); report("PASS: " + name); }
        catch (const std::exception& e) { report("FAIL: " + name + ": " + e.what()); }
    }
    using JsonFunction = romm_result_t (*)(romm_engine_t*, char*, size_t, size_t*);
    json query(JsonFunction fn) {
        size_t required = 0;
        auto rc = fn(engine, nullptr, 0, &required);
        if (rc != ROMM_ERROR_BUFFER_TOO_SMALL) check(rc);
        require(required > 0, "Empty JSON buffer");
        std::vector<char> buf(required);
        check(fn(engine, buf.data(), buf.size(), &required));
        return json::parse(buf.data());
    }
public:
    explicit Session(Reporter sink): report(std::move(sink)) {}
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
    ~Session() { if (engine) romm_engine_destroy(engine); }
    void initialize(const std::string& directory) {
        require(!engine, "Already initialized");
        require(romm_abi_version() == ROMM_ABI_VERSION, "ABI mismatch");
        check(romm_engine_create(directory.c_str(), nullptr, &engine));
#if defined(__SWITCH__)
        static bool sqlite_probe_passed = false;

        if (!sqlite_probe_passed) {
            switch_sqlite_probe::run(
                directory,
                [&](const std::string& message) {
                    report(message);
                }
            );

            sqlite_probe_passed = true;
        }
#endif

        require(query(romm_engine_get_settings).is_object(), "Invalid settings");
        report(std::string("PASS: Initialization, settings and ABI; engine ") + romm_version_string());
    }
    void apply_settings(const std::string& settings) {
        require(engine != nullptr, "Not initialized");
        report("RUN: Apply cache settings");
        check(romm_engine_set_settings(engine, settings.c_str()));
        report("PASS: Cache settings");

        auto requested = json::parse(settings);
        if (requested.contains("cache") &&
            requested["cache"].contains("max_size_mib")) {
            auto actual = query(romm_engine_get_settings);
            require(actual.at("cache").at("max_size_mib") ==
                    requested.at("cache").at("max_size_mib"),
                    "Cache settings read-back mismatch");
            report("PASS: Cache settings read-back");
        }
    }

    void verify_persisted_settings(
        const std::string& directory,
        const std::string& expected) {
        require(engine != nullptr, "Not initialized");

        report("RUN: Verify settings after engine restart");

        romm_engine_destroy(engine);
        engine = nullptr;

        initialize(directory);

        auto actual = query(romm_engine_get_settings);
        auto requested = json::parse(expected);

        require(actual.at("cache").at("max_size_mib") ==
                requested.at("cache").at("max_size_mib"),
                "Persisted cache settings mismatch");

        report("PASS: Settings persisted across engine restart");
    }

    json connect(const std::string& server, const std::string& user,
                 const std::string& password, const std::string& settings,
                 bool settings_applied = false) {
        require(engine != nullptr, "Not initialized");
        if (!settings_applied)
            apply_settings(settings);
        report("RUN: HTTPS protocol probe");
        romm_protocol_status_t status;
        check(romm_engine_probe_protocol(server.c_str(), &status));
        report("Protocol status: "+std::to_string(static_cast<int>(status)));
        require(status == ROMM_PROTOCOL_HTTPS_AVAILABLE, "HTTPS unavailable or untrusted");
        report("PASS: HTTPS protocol probe");
        report("RUN: Configure session (credentials not logged)");
        check(romm_engine_configure_session(engine, server.c_str(), user.c_str(), password.c_str(), 0));
        report("PASS: Session configuration");
        report("RUN: Authentication and catalog synchronization");
        const auto connection_result = romm_engine_connect(engine, 1);
#if defined(__SWITCH__) && defined(ROMM_SWITCH_VALIDATOR_DIAGNOSTICS)
        if (connection_result != ROMM_OK) {
            report(std::string("Connection stage: ") + romm_switch_connect_stage());
            report(std::string("SQLite operation: ") + romm_switch_sqlite_operation());
            report("SQLite extended error: " + std::to_string(romm_switch_sqlite_error()));
        }
#endif
        check(connection_result);
        report("PASS: Authentication and synchronization");
        report("RUN: Retrieve catalog");
        auto files = query(romm_engine_list_files);
        require(files.is_array(), "Invalid catalog");
        report("PASS: HTTPS, authentication and catalog: " + std::to_string(files.size()) + " files");
        return files;
    }
    void validate(romm_file_id_t id, uint64_t size, bool cartridge) {
        require(engine && size, "Invalid ROM or session");
        romm_handle_t handle;
        check(romm_engine_open_file(engine, id, &handle));
        struct Guard { romm_engine_t* e; romm_handle_t h; ~Guard(){romm_engine_close_file(e,h);} } guard{engine,handle};
        auto read = [&](uint64_t offset, size_t length) {
            std::vector<uint8_t> data(length);
            size_t count = 0;
            check(romm_engine_read_at(engine, handle, offset, data.data(), length, &count));
            require(count <= length, "Invalid read count");
            data.resize(count);
            return data;
        };
        test("EOF and short read", [&]{
            require(read(size-1,32).size()==1 && read(size,32).empty(), "Incorrect EOF");
        });
        if(size>block+16) test("Cross-block read",[&]{
            auto whole=read(block-16,32), a=read(block-16,16), b=read(block,16);
            a.insert(a.end(),b.begin(),b.end());
            require(whole.size()==32 && whole==a, "Cross-block mismatch");
        }); else report("SKIP: Cross-block read (small file)");
        test("Cache reuse",[&]{
            size_t n=static_cast<size_t>(std::min<uint64_t>(size,2048));
            auto a=read(0,n);
            auto before=query(romm_engine_stats).at("cache").at("cache_hits").get<uint64_t>();
            require(a.size()==n && a==read(0,n), "Read mismatch");
            require(query(romm_engine_stats).at("cache").at("cache_hits").get<uint64_t>()>before,"No cache hit");
        });
        if(cartridge) test("Complete cartridge read",[&]{
            for(uint64_t off=0;off<size;){
                auto n=static_cast<size_t>(std::min<uint64_t>(size-off,65536));
                require(read(off,n).size()==n,"Short read"); off+=n;
            }
        }); else test("Disc sequential and random reads",[&]{
            for(uint64_t i=0;i<88;++i){
                uint64_t off=i<64?std::min(size-1,i*2048):(i*104729*2048)%size;
                auto n=static_cast<size_t>(std::min<uint64_t>(size-off,2048));
                require(read(off,n).size()==n,"Short sector read");
            }
        });
        report("Statistics: "+query(romm_engine_stats).dump());
    }
};
}
