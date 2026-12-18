// The C API of a connected engine, against a RomM server on a loopback port.
#include "fake_romm.hpp"
#include <gtest/gtest.h>
#include <romm/romm.h>
#include <filesystem>
#include <random>
namespace fs = std::filesystem;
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
        close();
        std::error_code ignored;
        fs::remove_all(root, ignored);
    }
    void close() {
        romm_engine_destroy(engine);
        engine = nullptr;
    }
    void open(const char* platforms = nullptr) {
        close();
        ASSERT_EQ(romm_engine_create((root / "engine").string().c_str(), platforms, &engine), ROMM_OK);
        ASSERT_EQ(romm_engine_configure_session(engine, server.address().c_str(), "u", "p", 1), ROMM_OK);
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
    static bool has(const std::string& text, const std::string& part) {
        return text.find(part) != std::string::npos;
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
