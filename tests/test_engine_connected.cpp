// The C API of a connected engine, against a RomM server on a loopback port.
#include "fake_romm.hpp"
#include "trace_file.hpp"
#include <gtest/gtest.h>
#include <romm/romm.h>
#include <filesystem>
#include <fstream>
#include <future>
#include <random>
namespace fs = std::filesystem;
using namespace std::chrono_literals;
namespace {
class ConnectedEngine : public ::testing::Test {
  protected:
    void SetUp() override {
        std::random_device random;
        root = fs::temp_directory_path() /
               ("romm-connected-" + std::to_string(random()) + "-" + std::to_string(random()));
        fs::create_directories(root);
    }
    void TearDown() override {
        server.hold_list = server.hold_content = false;
        close();
        std::error_code ignored;
        fs::remove_all(root, ignored);
    }
    void close() {
        romm_engine_destroy(engine);
        engine = nullptr;
    }
    void open(const char* platforms = nullptr, int synchronize = 0) {
        close();
        ASSERT_EQ(romm_engine_create((root / "engine").string().c_str(), platforms, &engine), ROMM_OK);
        ASSERT_EQ(romm_engine_configure_session(engine, server.address().c_str(), "u", "p", 1), ROMM_OK);
        ASSERT_EQ(romm_engine_connect(engine, synchronize), ROMM_OK);
    }
    template <class F> std::string text(F call) {
        std::string out;
        std::size_t size = 0;
        auto result = call(nullptr, 0, &size);
        while (result == ROMM_ERROR_BUFFER_TOO_SMALL) { // also when it grew since the last call
            out.resize(size);
            result = call(out.data(), out.size(), &size);
        }
        if (result != ROMM_OK)
            return romm_result_string(result);
        out.resize(size - 1);
        return out;
    }
    std::string files() {
        return text([&](char* b, size_t n, size_t* r) { return romm_engine_list_files(engine, b, n, r); });
    }
    std::string everything() {
        return text([&](char* b, size_t n, size_t* r) { return romm_engine_list_content(engine, b, n, r); });
    }
    std::string settings() {
        return text([&](char* b, size_t n, size_t* r) { return romm_engine_get_settings(engine, b, n, r); });
    }
    std::string stats(romm_file_id_t id) {
        return text([&](char* b, size_t n, size_t* r) { return romm_engine_file_stats(engine, id, b, n, r); });
    }
    static bool has(const std::string& text, const std::string& part) {
        return text.find(part) != std::string::npos;
    }
    template <class F> static bool soon(F condition) {
        for (int i = 0; i < 5000 && !condition(); ++i)
            std::this_thread::sleep_for(1ms);
        return condition();
    }
    FakeRomM server;
    fs::path root;
    romm_engine_t* engine = nullptr;
};
} // namespace

TEST_F(ConnectedEngine, ListsOnlyTheSelectedPlatforms) {
    open(R"(["ngc"])");
    EXPECT_TRUE(has(files(), "Game1.iso"));
    EXPECT_FALSE(has(files(), "Game2.iso"));
    EXPECT_FALSE(has(everything(), "scph.bin"));
}
TEST_F(ConnectedEngine, SyncsAgainWhenThePlatformsChange) {
    open(R"(["ngc"])");
    open(R"(["ngc","psx"])");
    EXPECT_TRUE(has(files(), "Game1.iso"));
    EXPECT_TRUE(has(files(), "Game2.iso"));
    open(R"(["psx"])");
    EXPECT_FALSE(has(files(), "Game1.iso"));
    open();
    EXPECT_TRUE(has(files(), "Game1.iso"));
    auto requests = server.list_requests.load();
    open(R"(["ngc"])"); // the stored catalog holds every platform, so it has this one
    EXPECT_FALSE(has(files(), "Game2.iso"));
    EXPECT_EQ(server.list_requests, requests);
}
TEST_F(ConnectedEngine, ConnectingAsksForThePlatformsOnce) {
    ASSERT_EQ(romm_engine_create((root / "engine").string().c_str(), R"(["psx"])", &engine), ROMM_OK);
    ASSERT_EQ(romm_engine_configure_session(engine, server.address().c_str(), "u", "p", 1), ROMM_OK);
    auto before = server.platform_requests.load();
    ASSERT_EQ(romm_engine_connect(engine, 1), ROMM_OK);
    EXPECT_EQ(server.platform_requests, before + 1);
    EXPECT_TRUE(has(everything(), "scph.bin"));
}
TEST_F(ConnectedEngine, SendsThePasswordOnlyUntilItHasASession) {
    ASSERT_EQ(romm_engine_create((root / "engine").string().c_str(), nullptr, &engine), ROMM_OK);
    ASSERT_EQ(romm_engine_configure_session(engine, server.address().c_str(), "u", "p", 1), ROMM_OK);
    EXPECT_EQ(server.logins, 0u);
    auto before = server.password_checks.load();
    ASSERT_EQ(romm_engine_connect(engine, 1), ROMM_OK);
    romm_handle_t handle;
    char data[16];
    std::size_t count = 0;
    ASSERT_EQ(romm_engine_open_file(engine, 101, &handle), ROMM_OK);
    ASSERT_EQ(romm_engine_read_at(engine, handle, 0, data, sizeof data, &count), ROMM_OK);
    EXPECT_EQ(count, sizeof data);
    EXPECT_EQ(server.logins, 1u);
    EXPECT_EQ(server.password_checks, before + 1);
}
TEST_F(ConnectedEngine, KeepsTheFirmwareWhenItsListIsCutOff) {
    open();
    ASSERT_TRUE(has(everything(), "scph.bin"));
    server.drop_firmware = true;
    int published = 1;
    EXPECT_EQ(romm_engine_refresh_catalog(engine, 0, &published), ROMM_ERROR_NETWORK);
    EXPECT_EQ(published, 0);
    EXPECT_TRUE(has(everything(), "scph.bin"));
}
TEST_F(ConnectedEngine, ARefreshKeepsTheFirmwareTheServerCannotList) {
    open();
    ASSERT_TRUE(has(everything(), "scph.bin"));
    server.fail_firmware = true;
    int published = 0;
    EXPECT_EQ(romm_engine_refresh_catalog(engine, 0, &published), ROMM_OK);
    EXPECT_EQ(published, 1);
    EXPECT_TRUE(has(everything(), "scph.bin"));
}
TEST_F(ConnectedEngine, AppliesSettingsAtOnce) {
    open();
    ASSERT_EQ(romm_engine_set_settings(engine, R"({"cache":{"max_size_mib":300}})"), ROMM_OK);
    EXPECT_TRUE(has(stats(101), R"("max_cached_bytes":314572800)")) << stats(101);
    EXPECT_TRUE(has(files(), "Game1.iso"));
    char byte = 0;
    std::size_t count = 0;
    romm_handle_t file = 0;
    ASSERT_EQ(romm_engine_open_file(engine, 101, &file), ROMM_OK);
    EXPECT_EQ(romm_engine_set_settings(engine, "{}"), ROMM_ERROR_INVALID_STATE);
    EXPECT_EQ(romm_engine_read_at(engine, file, 70000, &byte, 1, &count), ROMM_OK);
    EXPECT_EQ(byte, FakeRomM::at(70000));
    ASSERT_EQ(romm_engine_close_file(engine, file), ROMM_OK);

    ASSERT_EQ(romm_engine_reset_settings(engine), ROMM_OK);
    EXPECT_TRUE(has(stats(101), R"("max_cached_bytes":2147483648)")) << stats(101);
}
#ifdef __linux__
TEST_F(ConnectedEngine, LeavesMemoryForOtherApps) {
    open();
    // More than any machine has, so the cache goes down to its minimum.
    ASSERT_EQ(romm_engine_set_settings(engine, R"({"cache":{"memory_reserve_mib":1000000000}})"),
              ROMM_OK);
    char byte = 0;
    std::size_t count = 0;
    romm_handle_t file = 0;
    ASSERT_EQ(romm_engine_open_file(engine, 101, &file), ROMM_OK);
    EXPECT_EQ(romm_engine_read_at(engine, file, 0, &byte, 1, &count), ROMM_OK);
    for (int i = 0; i < 2000 && !has(stats(101), R"("max_cached_bytes":134217728)"); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    EXPECT_TRUE(has(stats(101), R"("max_cached_bytes":134217728)")) << stats(101);
    ASSERT_EQ(romm_engine_close_file(engine, file), ROMM_OK);
}
#endif
TEST_F(ConnectedEngine, ClosingAFileEndsTheReadThatWaitsForIt) {
    open();
    romm_handle_t file = 0, other = 0;
    ASSERT_EQ(romm_engine_open_file(engine, 101, &file), ROMM_OK);
    ASSERT_EQ(romm_engine_open_file(engine, 102, &other), ROMM_OK);
    server.hold_content = true;
    auto read = [&](romm_handle_t h) {
        return std::async(std::launch::async, [this, h] {
            char byte = 0;
            std::size_t count = 0;
            return romm_engine_read_at(engine, h, 0, &byte, 1, &count);
        });
    };
    auto closed = read(file), kept = read(other);
    while (!server.held)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    EXPECT_EQ(romm_engine_close_file(engine, file), ROMM_OK);
    ASSERT_EQ(closed.wait_for(std::chrono::seconds(5)), std::future_status::ready);
    EXPECT_EQ(closed.get(), ROMM_ERROR_CANCELLED);
    EXPECT_EQ(kept.wait_for(std::chrono::milliseconds(0)), std::future_status::timeout);
    server.hold_content = false;
    EXPECT_EQ(kept.get(), ROMM_OK);
    EXPECT_EQ(romm_engine_close_file(engine, other), ROMM_OK);
}
TEST_F(ConnectedEngine, RemembersHowAGameStarts) {
    open();
    ASSERT_EQ(romm_engine_prefetch_file(engine, 101), ROMM_OK);
    romm_handle_t file = 0;
    ASSERT_EQ(romm_engine_open_file(engine, 101, &file), ROMM_OK);
    char byte = 0;
    std::size_t count = 0;
    EXPECT_EQ(romm_engine_read_at(engine, file, 0, &byte, 1, &count), ROMM_OK);
    ASSERT_EQ(romm_engine_close_file(engine, file), ROMM_OK);
    close();
    EXPECT_FALSE(fs::is_empty(root / "engine" / "launch"));
}
TEST_F(ConnectedEngine, KeepsRunningWhenSettingsCannotBeSaved) {
    open();
    ASSERT_EQ(romm_engine_set_settings(engine, R"({"cache":{"max_size_mib":300}})"), ROMM_OK);
    auto before = settings();
    // A folder in the way of the settings file.
    fs::remove(root / "engine" / "config.json");
    fs::create_directories(root / "engine" / "config.json" / "full");
    EXPECT_NE(romm_engine_set_settings(engine, R"({"cache":{"max_size_mib":400}})"), ROMM_OK);
    EXPECT_EQ(settings(), before);
    EXPECT_TRUE(has(files(), "Game1.iso")) << files();
    EXPECT_TRUE(has(stats(101), R"("max_cached_bytes":314572800)")) << stats(101);
}
TEST_F(ConnectedEngine, RefusesThreadCountsItCannotRun) {
    open();
    EXPECT_EQ(romm_engine_set_settings(engine, R"({"cache":{"background_workers":200000}})"),
              ROMM_ERROR_INVALID_ARGUMENT);
    EXPECT_EQ(romm_engine_set_settings(engine, R"({"cache":{"foreground_slots":200000}})"),
              ROMM_ERROR_INVALID_ARGUMENT);
    EXPECT_TRUE(has(files(), "Game1.iso")) << files();
}
TEST_F(ConnectedEngine, SettingsDoNotWaitForARead) {
    open();
    romm_handle_t file = 0;
    ASSERT_EQ(romm_engine_open_file(engine, 101, &file), ROMM_OK);
    server.hold_content = true;
    auto read = std::async(std::launch::async, [&] {
        char byte = 0;
        std::size_t count = 0;
        return romm_engine_read_at(engine, file, 0, &byte, 1, &count);
    });
    ASSERT_TRUE(soon([&] { return server.held > 0; }));
    auto change = std::async(std::launch::async, [&] { return romm_engine_set_settings(engine, "{}"); });
    auto done = change.wait_for(3s);
    server.hold_content = false;
    EXPECT_EQ(done, std::future_status::ready);
    EXPECT_EQ(change.get(), ROMM_ERROR_INVALID_STATE);
    EXPECT_EQ(read.get(), ROMM_OK);
}
TEST_F(ConnectedEngine, SettingsDoNotWaitForARefresh) {
    open();
    server.hold_list = true;
    auto refresh = std::async(std::launch::async, [&] {
        int published = 0;
        return romm_engine_refresh_catalog(engine, 0, &published);
    });
    ASSERT_TRUE(soon([&] { return server.held > 0; }));
    auto change = std::async(std::launch::async, [&] { return romm_engine_set_settings(engine, "{}"); });
    auto done = change.wait_for(3s);
    server.hold_list = false;
    EXPECT_EQ(done, std::future_status::ready);
    EXPECT_EQ(change.get(), ROMM_ERROR_INVALID_STATE);
    EXPECT_EQ(refresh.get(), ROMM_OK);
}
TEST_F(ConnectedEngine, PrefetchKnowsItsFilesAndOutlivesASettingsChange) {
    open();
    EXPECT_EQ(romm_engine_prefetch_file(engine, 999), ROMM_ERROR_NOT_FOUND);
    ASSERT_EQ(romm_engine_prefetch_file(engine, 101), ROMM_OK);
    ASSERT_EQ(romm_engine_set_settings(engine, R"({"cache":{"max_size_mib":300}})"), ROMM_OK);
    romm_handle_t file = 0;
    ASSERT_EQ(romm_engine_open_file(engine, 101, &file), ROMM_OK);
    auto whole = R"("cached_bytes":)" + std::to_string(FakeRomM::file_size) + ",";
    EXPECT_TRUE(soon([&] { return has(stats(101), whole); })) << stats(101);
}
// The blocks of a long download can be read as they arrive.
TEST_F(ConnectedEngine, ReadsABlockBeforeTheRestOfItsDownload) {
    open();
    ASSERT_EQ(romm_engine_set_settings(
                  engine, R"({"cache":{"block_size_mib":0.0625,"initial_buffer_blocks":32}})"),
              ROMM_OK);
    ASSERT_EQ(romm_engine_prefetch_file(engine, 101), ROMM_OK);
    server.hold_after = 3 * 65536 + 100;
    server.hold_content = true;
    romm_handle_t file = 0;
    ASSERT_EQ(romm_engine_open_file(engine, 101, &file), ROMM_OK);
    ASSERT_TRUE(soon([&] { return server.held > 0; }));
    auto read = std::async(std::launch::async, [&] {
        char byte = 0;
        std::size_t count = 0;
        EXPECT_EQ(romm_engine_read_at(engine, file, 2 * 65536 + 5, &byte, 1, &count), ROMM_OK);
        return byte;
    });
    auto done = read.wait_for(3s);
    server.hold_content = false;
    EXPECT_EQ(done, std::future_status::ready);
    EXPECT_EQ(read.get(), FakeRomM::at(2 * 65536 + 5));
}
namespace {
// Plays the first game of the server while recording.
class RecordedEngine : public ConnectedEngine {
  protected:
    void set(const std::string& json) {
        ASSERT_EQ(romm_engine_set_settings(engine, json.c_str()), ROMM_OK);
    }
    void start() {
        ASSERT_EQ(romm_engine_start_trace(engine, (root / "trace").string().c_str()), ROMM_OK);
    }
    TraceFile stop() {
        EXPECT_EQ(romm_engine_stop_trace(engine), ROMM_OK);
        return TraceFile(root / "trace");
    }
    void play() {
        ASSERT_EQ(romm_engine_open_file(engine, 101, &handle), ROMM_OK);
    }
    void read(std::uint64_t offset, std::size_t size = 16) {
        std::string data(size, '\0');
        std::size_t count = 0;
        ASSERT_EQ(romm_engine_read_at(engine, handle, offset, data.data(), size, &count), ROMM_OK);
        ASSERT_EQ(count, size);
    }
    static std::vector<int> sources(const TraceFile& f) {
        std::vector<int> out;
        for (auto& r : f.of(romm::Trace::Kind::read))
            out.push_back(r.detail);
        return out;
    }
    romm_handle_t handle = 0;
};
using Kind = romm::Trace::Kind;
} // namespace
TEST_F(RecordedEngine, NotesWhereEachReadCameFrom) {
    open();
    set(R"({"cache":{"block_size_mib":0.0625,"disk":{"path":")" + (root / "stored").string() +
        R"("},"progressive":{"enabled":false}}})");
    play();
    start();
    read(0);
    read(100);
    for (int i = 0; i < 5000 && !has(stats(101), R"("disk_cached_bytes":65536)"); ++i)
        std::this_thread::sleep_for(1ms);
    auto first = stop();
    EXPECT_EQ(sources(first), (std::vector<int>{romm::Trace::network, romm::Trace::ram}));
    EXPECT_EQ(first.of(Kind::storage_write).size(), 1u);
    ASSERT_EQ(romm_engine_close_file(engine, handle), ROMM_OK);

    open();
    play();
    start();
    read(0);
    read(65530);
    read(4000000, 0);
    auto second = stop();
    EXPECT_EQ(sources(second),
              (std::vector<int>{romm::Trace::storage, romm::Trace::ram | romm::Trace::network, 0}));
    EXPECT_EQ(second.of(Kind::storage_read).size(), 1u);
    ASSERT_EQ(second.of(Kind::request).size(), 1u);
    auto request = second.of(Kind::request)[0];
    EXPECT_EQ(request.offset, 65536u);
    EXPECT_EQ(request.size, 65536u);
    EXPECT_EQ(request.detail, 0);
    EXPECT_LE(request.first, request.duration);
    auto file = second.of(Kind::file).at(0);
    EXPECT_EQ(file.size, 101u);
    EXPECT_EQ(second.of(Kind::file).back().offset, FakeRomM::file_size);
}
TEST_F(RecordedEngine, NotesAReadThatWaitedForADownload) {
    open();
    set(R"({"cache":{"progressive":{"enabled":false}}})");
    play();
    start();
    server.hold_content = true;
    auto downloading = std::async(std::launch::async, [&] { read(0); });
    ASSERT_TRUE(soon([&] { return server.held.load() == 1; }));
    auto waiting = std::async(std::launch::async, [&] { read(5000); });
    ASSERT_TRUE(soon([&] { return has(text([&](char* b, size_t n, size_t* r) { return romm_engine_stats(engine, b, n, r); }), R"("pending_waits":1)"); }));
    server.hold_content = false;
    downloading.get();
    waiting.get();
    auto reads = stop().of(Kind::read);
    ASSERT_EQ(reads.size(), 2u);
    for (auto& r : reads)
        EXPECT_EQ(r.detail, r.offset ? romm::Trace::waited : romm::Trace::network);
    EXPECT_NE(reads[0].thread, reads[1].thread);
}
TEST_F(RecordedEngine, NotesTheBackgroundDownload) {
    open();
    ASSERT_EQ(romm_engine_prefetch_file(engine, 101), ROMM_OK);
    start();
    play();
    ASSERT_TRUE(soon([&] { return has(stats(101), R"("downloading":false)"); }));
    auto f = stop();
    ASSERT_EQ(f.of(Kind::window).size(), 1u);
    EXPECT_EQ(f.of(Kind::window)[0].size, 2u);
    EXPECT_EQ(f.of(Kind::settled).size(), 1u);
    std::uint64_t bytes = 0;
    for (auto& r : f.of(Kind::request)) {
        EXPECT_EQ(r.detail, romm::Trace::background);
        bytes += r.size;
    }
    EXPECT_EQ(bytes, FakeRomM::file_size);
}
TEST_F(RecordedEngine, NotesFailuresEvictionsAndSlowFrames) {
    open();
    set(R"({"cache":{"max_size_mib":1,"block_size_mib":1,"progressive":{"enabled":false}}})");
    play();
    EXPECT_EQ(romm_engine_trace_frame(engine, 50000000), ROMM_OK); // not recording yet
    start();
    read(0);
    read(1 << 20);
    std::this_thread::sleep_for(50ms); // so that the frame lies within the recording
    EXPECT_EQ(romm_engine_trace_frame(engine, 50000000), ROMM_OK);
    auto f = stop();
    ASSERT_EQ(f.of(Kind::eviction).size(), 1u);
    EXPECT_EQ(f.of(Kind::eviction)[0].offset, 0u);
    ASSERT_EQ(f.of(Kind::frame).size(), 1u);
    EXPECT_EQ(f.of(Kind::frame)[0].duration, 50000u);
}
TEST_F(RecordedEngine, HoldsNothingPrivate) {
    open();
    const auto stored = (root / "private-folder").string();
    set(R"({"cache":{"disk":{"path":")" + stored + R"("}}})");
    play();
    start();
    read(0);
    auto f = stop();
    EXPECT_EQ(f.header["settings"]["cache"]["disk"]["path"], true);
    EXPECT_EQ(f.header["settings"]["cache"]["block_size_mib"], 1);
    for (auto& secret : {std::string("private-folder"), std::string("Game1"), server.address(),
                         std::string("127.0.0.1")})
        EXPECT_FALSE(has(f.text, secret)) << secret;
}
TEST_F(RecordedEngine, RejectsAPathThatCannotBeWritten) {
    open();
    EXPECT_EQ(romm_engine_start_trace(engine, (root / "no" / "trace").string().c_str()),
              ROMM_ERROR_STORAGE);
    EXPECT_EQ(romm_engine_start_trace(engine, ""), ROMM_ERROR_INVALID_ARGUMENT);
    EXPECT_EQ(romm_engine_stop_trace(engine), ROMM_OK);
}
TEST_F(ConnectedEngine, SavesTheConnectionThroughTheCApi) {
    const auto folder = (root / "engine").string();
    ASSERT_EQ(romm_engine_create(folder.c_str(), nullptr, &engine), ROMM_OK);
    EXPECT_EQ(romm_engine_configure(engine, server.address().c_str(), "u", "p", 0),
              ROMM_ERROR_PROTOCOL);
    ASSERT_EQ(romm_engine_configure(engine, server.address().c_str(), "u", "p", 1), ROMM_OK);
    int saved = 0;
    ASSERT_EQ(romm_engine_has_connection(engine, &saved), ROMM_OK);
    EXPECT_EQ(saved, 1);
    EXPECT_EQ(romm_engine_test_connection(engine), ROMM_OK);
    close();
    ASSERT_EQ(romm_engine_create(folder.c_str(), nullptr, &engine), ROMM_OK);
    ASSERT_EQ(romm_engine_connect(engine, 0), ROMM_OK); // with the saved connection
    EXPECT_EQ(romm_engine_configure(engine, server.address().c_str(), "u", "p", 1),
              ROMM_ERROR_INVALID_STATE);
    EXPECT_EQ(romm_engine_forget_connection(engine), ROMM_ERROR_INVALID_STATE);
    ASSERT_EQ(romm_engine_disconnect(engine), ROMM_OK);
    ASSERT_EQ(romm_engine_forget_connection(engine), ROMM_OK);
    ASSERT_EQ(romm_engine_has_connection(engine, &saved), ROMM_OK);
    EXPECT_EQ(saved, 0);
    EXPECT_EQ(romm_engine_connect(engine, 0), ROMM_ERROR_INVALID_STATE);
}
TEST_F(ConnectedEngine, ConfigureAndForgetEndTheSession) {
    ASSERT_EQ(romm_engine_create((root / "engine").string().c_str(), nullptr, &engine), ROMM_OK);
    ASSERT_EQ(romm_engine_configure_session(engine, server.address().c_str(), "session", "s", 1),
              ROMM_OK);
    ASSERT_EQ(romm_engine_forget_connection(engine), ROMM_OK);
    int saved = 1;
    ASSERT_EQ(romm_engine_has_connection(engine, &saved), ROMM_OK);
    EXPECT_EQ(saved, 0);
    EXPECT_EQ(romm_engine_connect(engine, 0), ROMM_ERROR_INVALID_STATE);
    ASSERT_EQ(romm_engine_configure_session(engine, server.address().c_str(), "session", "s", 1),
              ROMM_OK);
    ASSERT_EQ(romm_engine_configure(engine, server.address().c_str(), "saved", "vault", 1),
              ROMM_OK);
    ASSERT_EQ(romm_engine_test_connection(engine), ROMM_OK);
    EXPECT_EQ(server.credentials(), "c2F2ZWQ6dmF1bHQ="); // saved:vault, not the session's
}
TEST_F(ConnectedEngine, SessionNeedsApprovedHttpAndNoConnection) {
    ASSERT_EQ(romm_engine_create((root / "engine").string().c_str(), nullptr, &engine), ROMM_OK);
    EXPECT_EQ(romm_engine_configure_session(engine, server.address().c_str(), "u", "p", 0),
              ROMM_ERROR_PROTOCOL);
    EXPECT_EQ(server.passwords, 0u);
    open();
    EXPECT_EQ(romm_engine_configure_session(engine, server.address().c_str(), "u", "p", 1),
              ROMM_ERROR_INVALID_STATE);
}
TEST_F(ConnectedEngine, ProbesTheProtocol) {
    romm_protocol_status_t status = -1;
    ASSERT_EQ(romm_engine_probe_protocol(server.address().c_str(), &status), ROMM_OK);
    EXPECT_EQ(status, ROMM_PROTOCOL_HTTP_APPROVAL_REQUIRED);
    const RefusingPort closed;
    ASSERT_EQ(romm_engine_probe_protocol(closed.address().c_str(), &status), ROMM_OK);
    EXPECT_EQ(status, ROMM_PROTOCOL_UNAVAILABLE);
}
TEST_F(ConnectedEngine, TestsTheConnectionItWouldUse) {
    ASSERT_EQ(romm_engine_create((root / "engine").string().c_str(), nullptr, &engine), ROMM_OK);
    ASSERT_EQ(romm_engine_configure_session(engine, server.address().c_str(), "u", "p", 1),
              ROMM_OK);
    EXPECT_EQ(romm_engine_test_connection(engine), ROMM_OK);
    server.reject_credentials = true;
    EXPECT_EQ(romm_engine_test_connection(engine), ROMM_ERROR_AUTHENTICATION);
    server.reject_credentials = false;
    ASSERT_EQ(romm_engine_connect(engine, 0), ROMM_OK);
    EXPECT_EQ(romm_engine_test_connection(engine), ROMM_OK);
    server.reject_credentials = true;
    EXPECT_EQ(romm_engine_test_connection(engine), ROMM_ERROR_AUTHENTICATION);
}
TEST_F(ConnectedEngine, ReadsReportWhyTheServerFailed) {
    open();
    ASSERT_EQ(romm_engine_set_settings(engine, R"({"cache":{"retry_delay":0.01}})"), ROMM_OK);
    auto first_read = [&](romm_file_id_t id) {
        romm_handle_t handle = 0;
        char data[16];
        std::size_t count = 1;
        const auto opened = romm_engine_open_file(engine, id, &handle);
        if (opened != ROMM_OK)
            return opened;
        const auto result = romm_engine_read_at(engine, handle, 0, data, sizeof data, &count);
        EXPECT_EQ(romm_engine_close_file(engine, handle), ROMM_OK);
        return result;
    };
    server.reject_credentials = true;
    EXPECT_EQ(first_read(101), ROMM_ERROR_AUTHENTICATION);
    server.reject_credentials = false;
    server.missing = true;
    EXPECT_EQ(first_read(102), ROMM_ERROR_CONTENT_UNAVAILABLE);
    server.missing = false;
    server.away = true;
    EXPECT_EQ(first_read(101), ROMM_ERROR_NETWORK);
}
