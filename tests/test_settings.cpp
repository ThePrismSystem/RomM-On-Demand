#include <gtest/gtest.h>
#include "settings.hpp"

#include <filesystem>
#include <fstream>
#include <openssl/rand.h>

using romm::default_settings;
using romm::normalize_settings;
using romm::Settings;
using romm::SettingsStore;

namespace {

class SettingsPersistence : public testing::Test {
  protected:
    std::filesystem::path directory;

    void SetUp() override {
        unsigned char bytes[16];
        ASSERT_EQ(RAND_bytes(bytes, sizeof(bytes)), 1);

        static constexpr char hex[] = "0123456789abcdef";
        std::string name = "romm-settings-";

        for (auto byte : bytes) {
            name += hex[byte >> 4];
            name += hex[byte & 15];
        }

        directory = std::filesystem::temp_directory_path() / name;

        ASSERT_TRUE(std::filesystem::create_directory(directory));
    }

    void TearDown() override {
        if (!directory.empty())
            std::filesystem::remove_all(directory);
    }
};

} // namespace

TEST(SettingsValidation, Defaults) {
    const auto settings = default_settings();

    EXPECT_EQ(settings["catalog"]["page_size"], 100);
    EXPECT_EQ(settings["cache"]["max_size_mib"], 2048);
    EXPECT_EQ(settings["filesystem"]["mount_point"], "~/RomM_Library");
}

TEST(SettingsValidation, RecursiveMerge) {
    const auto settings = normalize_settings({{"cache", {{"background_workers", 4}}}});

    EXPECT_EQ(settings["cache"]["background_workers"], 4);
    EXPECT_EQ(settings["cache"]["block_size_mib"], 1);
}

TEST(SettingsValidation, RemovesLegacyCredentials) {
    const auto settings = normalize_settings({{"server", "example.invalid"},
                                              {"username", "synthetic-user"},
                                              {"password", "synthetic-password"}});

    EXPECT_EQ(settings, default_settings());
}

TEST(SettingsValidation, RejectsUnknownSetting) {
    EXPECT_THROW(normalize_settings({{"unknown", true}}), std::invalid_argument);
}

TEST(SettingsValidation, RejectsInvalidCapacity) {
    EXPECT_THROW(normalize_settings({{"cache", {{"block_size_mib", 8}, {"max_size_mib", 4}}}}),
                 std::invalid_argument);
}

TEST(SettingsValidation, DefaultBlockIsOneMebibyte) {
    EXPECT_EQ(romm::block_size_bytes(default_settings()), 1048576u);
}

TEST(SettingsValidation, AcceptsFractionalBlockSize) {
    const auto settings = normalize_settings({{"cache", {{"block_size_mib", 0.25}}}});
    EXPECT_EQ(romm::block_size_bytes(settings), 262144u);
}

TEST(SettingsValidation, KeepsWholeMebibyteBlockSizes) {
    const auto settings = normalize_settings({{"cache", {{"block_size_mib", 2}}}});
    EXPECT_EQ(romm::block_size_bytes(settings), 2097152u);
}

TEST(SettingsValidation, RejectsBlockSizeBelow64KiB) {
    EXPECT_THROW(normalize_settings({{"cache", {{"block_size_mib", 0.03125}}}}),
                 std::invalid_argument);
}

TEST(SettingsValidation, RejectsBlockSizeOffA64KiBStep) {
    EXPECT_THROW(normalize_settings({{"cache", {{"block_size_mib", 0.3}}}}), std::invalid_argument);
}

TEST(SettingsValidation, WritesWholeBlockSizesWithoutAFraction) {
    const auto dump = [](double size) {
        return normalize_settings({{"cache", {{"block_size_mib", size}}}})["cache"]["block_size_mib"]
            .dump();
    };
    EXPECT_EQ(dump(1.0), "1");
    EXPECT_EQ(dump(2.0), "2");
    EXPECT_EQ(dump(0.25), "0.25");
    EXPECT_EQ(dump(1.5), "1.5");
}

TEST(SettingsValidation, LimitsParallelRequests) {
    for (const auto* key : {"background_workers", "foreground_slots"}) {
        EXPECT_NO_THROW(normalize_settings({{"cache", {{key, 256}}}}));
        EXPECT_THROW(normalize_settings({{"cache", {{key, 257}}}}), std::invalid_argument);
    }
}

TEST(SettingsValidation, RejectsBooleanInteger) {
    EXPECT_THROW(normalize_settings({{"catalog", {{"page_size", true}}}}), std::invalid_argument);
}

TEST(SettingsValidation, RejectsInvalidFraction) {
    EXPECT_THROW(
        normalize_settings({{"cache", {{"read_ahead", {{"maximum_cache_fraction", 1.5}}}}}}),
        std::invalid_argument);
}

TEST(SettingsValidation, RejectsInvalidTimeout) {
    EXPECT_THROW(normalize_settings({{"cache", {{"timeout", Settings::array({0, 60})}}}}),
                 std::invalid_argument);
}

TEST_F(SettingsPersistence, MissingFileUsesDefaults) {
    SettingsStore store(directory / "config.json");
    EXPECT_EQ(store.load(), default_settings());
}

TEST_F(SettingsPersistence, RoundTrip) {
    SettingsStore store(directory / "config.json");

    const auto saved = store.save({{"catalog", {{"page_size", 200}}}});

    EXPECT_EQ(store.load(), saved);
    EXPECT_EQ(store.load()["catalog"]["page_size"], 200);
}

TEST_F(SettingsPersistence, InvalidUpdatePreservesFile) {
    SettingsStore store(directory / "config.json");

    const auto original = store.save({{"catalog", {{"page_size", 200}}}});

    EXPECT_THROW(store.save({{"catalog", {{"page_size", 0}}}}), std::invalid_argument);

    EXPECT_EQ(store.load(), original);
}

TEST_F(SettingsPersistence, RejectsCorruptFile) {
    const auto path = directory / "config.json";

    {
        std::ofstream stream(path);
        stream << "invalid JSON";
    }

    SettingsStore store(path);

    EXPECT_THROW(store.load(), Settings::exception);
}

TEST_F(SettingsPersistence, ReplacesExistingFile) {
    SettingsStore store(directory / "config.json");

    store.save({{"catalog", {{"page_size", 200}}}});

    store.save({{"catalog", {{"page_size", 300}}}});

    EXPECT_EQ(store.load()["catalog"]["page_size"], 300);
}

TEST_F(SettingsPersistence, RestrictsFilePermissions) {
    const auto path = directory / "config.json";

    SettingsStore store(path);
    store.save(Settings::object());

#ifndef _WIN32
    EXPECT_EQ(std::filesystem::status(path).permissions(),
              std::filesystem::perms::owner_read | std::filesystem::perms::owner_write);
#endif
}

TEST_F(SettingsPersistence, LeavesNoTemporaryFiles) {
    SettingsStore store(directory / "config.json");

    store.save(Settings::object());
    store.save(Settings::object());

    unsigned count = 0;

    for (const auto& entry : std::filesystem::directory_iterator(directory)) {
        EXPECT_EQ(entry.path().filename().string(), "config.json");

        ++count;
    }

    EXPECT_EQ(count, 1u);
}

TEST_F(SettingsPersistence, FailedReplacementCleansTemporaryFile) {
    const auto destination = directory / "config.json";

    std::filesystem::create_directory(destination);

    SettingsStore store(destination);

    EXPECT_THROW(store.save(Settings::object()), std::exception);

    EXPECT_TRUE(std::filesystem::is_directory(destination));

    unsigned count = 0;

    for (const auto& entry : std::filesystem::directory_iterator(directory)) {
        EXPECT_EQ(entry.path(), destination);
        ++count;
    }

    EXPECT_EQ(count, 1u);
}

TEST_F(SettingsPersistence, WritesTheMemoryReserveOnlyWhenUsed) {
    SettingsStore store(directory / "config.json");
    store.save({{"cache", {{"memory_reserve_mib", 0}}}});
    std::ifstream saved(directory / "config.json");
    EXPECT_FALSE(romm::Settings::parse(saved)["cache"].contains("memory_reserve_mib"));
    store.save({{"cache", {{"memory_reserve_mib", 3000}}}});
    EXPECT_EQ(store.load()["cache"]["memory_reserve_mib"], 3000);
}

TEST_F(SettingsPersistence, WritesWhenOrdersAreSharedOnlyWhenChanged) {
    SettingsStore store(directory / "config.json");
    store.save({{"cache", {{"max_size_mib", 300}}}});
    std::ifstream saved(directory / "config.json");
    EXPECT_FALSE(romm::Settings::parse(saved)["cache"]["progressive"].contains("share_order_after_seconds"));
    store.save({{"cache", {{"progressive", {{"share_order_after_seconds", 0}}}}}});
    EXPECT_EQ(store.load()["cache"]["progressive"]["share_order_after_seconds"], 0);
}

TEST(SettingsValidation, LeavesMemoryAloneByDefault) {
    EXPECT_EQ(default_settings()["cache"]["memory_reserve_mib"], 0);
    EXPECT_THROW(normalize_settings({{"cache", {{"memory_reserve_mib", -1}}}}),
                 std::invalid_argument);
}

TEST(SettingsValidation, StorageCacheDefaults) {
    EXPECT_EQ(default_settings()["cache"]["disk"],
              (romm::Settings{{"path", ""}, {"max_size_mib", 4096}}));
}

TEST(SettingsValidation, RejectsAStorageCacheSmallerThanABlock) {
    EXPECT_THROW(normalize_settings({{"cache",
                                      {{"block_size_mib", 2.0},
                                       {"disk", {{"path", "/x"}, {"max_size_mib", 1}}}}}}),
                 std::invalid_argument);
}

TEST(SettingsValidation, AllowsATinyLimitWhenStorageIsOff) {
    EXPECT_NO_THROW(normalize_settings({{"cache",
                                         {{"block_size_mib", 2.0},
                                          {"disk", {{"path", ""}, {"max_size_mib", 1}}}}}}));
}
