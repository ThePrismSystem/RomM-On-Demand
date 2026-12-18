#include <gtest/gtest.h>
#include <romm/romm.h>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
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
        auto json = R"({"cache":{"disk":{"path":")" + path.string() + R"("}}})";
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
