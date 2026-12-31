#include <gtest/gtest.h>
#include <romm/romm.h>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#ifndef _WIN32
#include <unistd.h>
#endif
namespace fs = std::filesystem;
namespace {
class EngineDiskCache : public ::testing::Test {
  protected:
    void SetUp() override {
        std::random_device random;
        root = fs::temp_directory_path() /
               ("romm-engine-disk-" + std::to_string(random()) + "-" + std::to_string(random()));
        fs::create_directories(root / "a" / "romm-cache-v1");
        std::ofstream(root / "a" / "romm-cache-v1" / "x") << "x";
        std::ofstream(root / "a" / "keep") << "keep";
        ASSERT_EQ(romm_engine_create((root / "engine").string().c_str(), "[]", &engine), ROMM_OK);
    }
    void TearDown() override {
        romm_engine_destroy(engine);
        std::error_code ignored;
        fs::remove_all(root, ignored);
    }
    romm_result_t use(const fs::path& path) {
        auto json = R"({"cache":{"disk":{"path":")" + path.generic_string() + R"("}}})";
        return romm_engine_set_settings(engine, json.c_str());
    }
    fs::path root;
    romm_engine_t* engine = nullptr;
};
} // namespace
TEST_F(EngineDiskCache, NewDiskPathErasesTheOldCache) {
    ASSERT_EQ(use(root / "a"), ROMM_OK);
    EXPECT_TRUE(fs::exists(root / "a" / "romm-cache-v1" / "x"));
    ASSERT_EQ(use(root / "b"), ROMM_OK);
    EXPECT_FALSE(fs::exists(root / "a" / "romm-cache-v1"));
    EXPECT_TRUE(fs::exists(root / "a" / "keep"));
}
TEST_F(EngineDiskCache, ClearWhileDisconnectedErasesTheFolder) {
    ASSERT_EQ(use(root / "a"), ROMM_OK);
    EXPECT_EQ(romm_engine_clear_disk_cache(engine), ROMM_OK);
    EXPECT_FALSE(fs::exists(root / "a" / "romm-cache-v1"));
    EXPECT_TRUE(fs::exists(root / "a" / "keep"));
}
TEST_F(EngineDiskCache, ClearRejectsANullEngine) {
    EXPECT_EQ(romm_engine_clear_disk_cache(nullptr), ROMM_ERROR_INVALID_ARGUMENT);
}
TEST_F(EngineDiskCache, SpellingThePathDifferentlyKeepsTheCache) {
    ASSERT_EQ(use(root / "a"), ROMM_OK);
    ASSERT_EQ(use(root / "a" / ""), ROMM_OK);
    ASSERT_EQ(use(root / "b" / ".." / "a"), ROMM_OK);
    EXPECT_TRUE(fs::exists(root / "a" / "romm-cache-v1" / "x"));
}
TEST_F(EngineDiskCache, SettingsFileStaysReadableByEarlierVersions) {
    // Each read closes the file again: Windows can't replace a file that is still open.
    auto read = [&] {
        std::ifstream in(root / "engine" / "config.json");
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    };
    ASSERT_EQ(romm_engine_set_settings(engine, R"({"cache":{"max_size_mib":300}})"), ROMM_OK);
    std::string saved = read();
    EXPECT_EQ(saved.find("\"disk\""), std::string::npos) << saved;
    EXPECT_NE(saved.find("\"block_size_mib\": 1,"), std::string::npos) << saved;
    ASSERT_EQ(use(root / "a"), ROMM_OK);
    saved = read();
    EXPECT_NE(saved.find("\"disk\""), std::string::npos) << saved;
}
#ifndef _WIN32
TEST_F(EngineDiskCache, ClearReportsWhatItCannotDelete) {
    if (::geteuid() == 0)
        GTEST_SKIP() << "root may delete anything";
    ASSERT_EQ(use(root / "a"), ROMM_OK);
    auto folder = root / "a" / "romm-cache-v1";
    fs::permissions(folder, fs::perms::owner_read | fs::perms::owner_exec);
    EXPECT_EQ(romm_engine_clear_disk_cache(engine), ROMM_ERROR_STORAGE);
    fs::permissions(folder, fs::perms::owner_all);
    EXPECT_EQ(romm_engine_clear_disk_cache(engine), ROMM_OK);
    EXPECT_FALSE(fs::exists(folder));
}
#endif
