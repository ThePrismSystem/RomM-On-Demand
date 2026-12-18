// The C API of a connected engine, against a RomM server on a loopback port.
#include "fake_romm.hpp"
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
    void open(const char* platforms = nullptr, const char* settings = "{}") {
        close();
        ASSERT_EQ(romm_engine_create((root / "engine").string().c_str(), platforms, &engine), ROMM_OK);
        ASSERT_EQ(romm_engine_configure_session(engine, server.address().c_str(), "u", "p", 1), ROMM_OK);
        ASSERT_EQ(romm_engine_set_settings(engine, settings), ROMM_OK);
        ASSERT_EQ(romm_engine_connect(engine, 0), ROMM_OK);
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
    std::string totals() {
        return text([&](char* b, size_t n, size_t* r) { return romm_engine_stats(engine, b, n, r); });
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
TEST_F(ConnectedEngine, KeepsTheFirmwareWhenItsListIsCutOff) {
    open();
    ASSERT_TRUE(has(everything(), "scph.bin"));
    server.drop_firmware = true;
    int published = 1;
    EXPECT_EQ(romm_engine_refresh_catalog(engine, 0, &published), ROMM_ERROR_NETWORK);
    EXPECT_EQ(published, 0);
    EXPECT_TRUE(has(everything(), "scph.bin"));
}
// The blocks of a long request can be read as they arrive.
TEST_F(ConnectedEngine, ReadsABlockBeforeTheRestOfItsRequest) {
    open(nullptr, R"({"cache":{"block_size_mib":0.0625}})");
    romm_handle_t file = 0;
    ASSERT_EQ(romm_engine_open_file(engine, 101, &file), ROMM_OK);
    server.hold_after = 3 * 65536 + 100;
    server.hold_content = true;
    auto all = std::async(std::launch::async, [&] {
        std::string bytes(8 * 65536, '\0');
        std::size_t count = 0;
        EXPECT_EQ(romm_engine_read_at(engine, file, 0, bytes.data(), bytes.size(), &count), ROMM_OK);
        return count;
    });
    ASSERT_TRUE(soon([&] { return server.held > 0; }));
    auto one = std::async(std::launch::async, [&] {
        char byte = 0;
        std::size_t count = 0;
        EXPECT_EQ(romm_engine_read_at(engine, file, 2 * 65536 + 5, &byte, 1, &count), ROMM_OK);
        return byte;
    });
    auto done = one.wait_for(3s);
    server.hold_content = false;
    EXPECT_EQ(done, std::future_status::ready);
    EXPECT_EQ(one.get(), FakeRomM::at(2 * 65536 + 5));
    EXPECT_EQ(all.get(), 8u * 65536);
}
TEST_F(ConnectedEngine, DownloadsTheWholeGameBeingPlayed) {
    open();
    EXPECT_EQ(romm_engine_prefetch_file(engine, 999), ROMM_ERROR_NOT_FOUND);
    ASSERT_EQ(romm_engine_prefetch_file(engine, 101), ROMM_OK);
    romm_handle_t file = 0;
    ASSERT_EQ(romm_engine_open_file(engine, 101, &file), ROMM_OK);
    auto whole = R"("cached_bytes":)" + std::to_string(FakeRomM::file_size) + ",";
    EXPECT_TRUE(soon([&] { return has(totals(), whole); })) << totals();
}
TEST_F(ConnectedEngine, ReportsTheStatsOfOneFile) {
    open(nullptr, R"({"cache":{"block_size_mib":1}})");
    romm_handle_t file = 0;
    ASSERT_EQ(romm_engine_open_file(engine, 101, &file), ROMM_OK);
    char byte = 0;
    std::size_t count = 0;
    ASSERT_EQ(romm_engine_read_at(engine, file, 5, &byte, 1, &count), ROMM_OK);
    EXPECT_TRUE(has(stats(101), R"("cached_bytes":1048576,)")) << stats(101);
    EXPECT_TRUE(has(stats(101), R"("downloading":false)")) << stats(101);
    EXPECT_TRUE(has(stats(102), R"("cached_bytes":0,)")) << stats(102);
    EXPECT_TRUE(has(stats(102), R"("total_cached_bytes":1048576)")) << stats(102);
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
TEST_F(ConnectedEngine, StillDownloadsThePlayedGameAfterASettingsChange) {
    open();
    ASSERT_EQ(romm_engine_prefetch_file(engine, 101), ROMM_OK);
    ASSERT_EQ(romm_engine_set_settings(engine, R"({"cache":{"max_size_mib":300}})"), ROMM_OK);
    romm_handle_t file = 0;
    ASSERT_EQ(romm_engine_open_file(engine, 101, &file), ROMM_OK);
    auto whole = R"("cached_bytes":)" + std::to_string(FakeRomM::file_size) + ",";
    EXPECT_TRUE(soon([&] { return has(stats(101), whole); })) << stats(101);
}
