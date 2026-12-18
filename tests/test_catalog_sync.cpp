#include "catalog_sync.hpp"

#include <gtest/gtest.h>
#include <openssl/rand.h>

#include <filesystem>
#include <set>
#include <string>
#include <vector>

using romm::Catalog;
using romm::HttpResponse;
using romm::RomMApi;

namespace {

HttpResponse response(const std::string& body) {
    HttpResponse result;
    result.status = 200;
    result.body.assign(body.begin(), body.end());
    return result;
}

// One available GameCube ROM stored under a "gc" folder, as RomM reports it.
constexpr const char* GAMECUBE_PAGE = R"({"total":1,"items":[{
    "id":10,"platform_id":7,"platform_slug":"ngc","platform_fs_slug":"gc",
    "name":"Game","fs_name":"Game.rvz","fs_path":"roms/gc","full_path":"roms/gc/Game.rvz",
    "fs_size_bytes":5,"has_file_on_disk":true,"missing_from_fs":false,
    "files":[{"id":20,"rom_id":10,"file_name":"Game.rvz","file_path":"roms/gc",
              "full_path":"roms/gc/Game.rvz","file_size_bytes":5}]}]})";

constexpr const char* PLATFORMS = R"([{"id":7,"slug":"ngc","fs_slug":"gc"},
                                      {"id":9,"slug":"psx","fs_slug":"psx"}])";

// Answers like a RomM server with one GameCube game and the given firmware.
RomMApi server_with_firmware(const std::string& firmware, long status = 200,
                             const std::string& platforms = PLATFORMS) {
    return RomMApi("https://example.invalid", "test", "password",
                   [=](const auto& url, const auto&, const auto&) {
                       if (url.find("/api/firmware") != std::string::npos) {
                           auto result = response(firmware);
                           result.status = status;
                           return result;
                       }
                       if (url.find("/api/platforms") != std::string::npos)
                           return response(platforms);
                       return response(GAMECUBE_PAGE);
                   });
}

constexpr const char* GAMECUBE_FIRMWARE = R"({"id":1,"platform_id":7,"file_name":"IPL.bin",
    "file_path":"bios/gc","full_path":"bios/gc/IPL.bin","file_size_bytes":4})";
constexpr const char* PLAYSTATION_FIRMWARE = R"({"id":2,"platform_id":9,"file_name":"scph.bin",
    "file_path":"bios/psx","full_path":"bios/psx/scph.bin","file_size_bytes":4})";

std::string list_of(const std::string& a, const std::string& b) {
    return "[" + a + "," + b + "]";
}

class CatalogSyncTest : public testing::Test {
  protected:
    std::filesystem::path directory;

    void SetUp() override {
        unsigned char bytes[16];
        ASSERT_EQ(RAND_bytes(bytes, sizeof(bytes)), 1);
        std::string suffix;
        constexpr char hex[] = "0123456789abcdef";
        for (auto byte : bytes) {
            suffix += hex[byte >> 4];
            suffix += hex[byte & 15];
        }
        directory = std::filesystem::temp_directory_path() / ("romm-sync-test-" + suffix);
        ASSERT_TRUE(std::filesystem::create_directory(directory));
    }

    void TearDown() override {
        std::error_code ignored;
        std::filesystem::remove_all(directory, ignored);
    }
};

} // namespace

TEST_F(CatalogSyncTest, SkipsFirmwareItCannotPlaceAndKeepsTheRest) {
    for (const std::string bad : {
             R"({"id":3,"platform_id":7,"file_name":"a.bin","full_path":"bios//gc/a.bin",
                 "file_size_bytes":4})",
             R"({"id":3,"platform_id":7,"file_name":"a.bin","full_path":"bios/gc/b.bin",
                 "file_size_bytes":4})",
             R"({"id":3,"platform_id":99,"file_name":"a.bin","full_path":"bios/x/a.bin",
                 "file_size_bytes":4})",
             R"({"id":3,"platform_id":7})"}) {
        SCOPED_TRACE(bad);
        const auto api = server_with_firmware(list_of(bad, GAMECUBE_FIRMWARE));
        Catalog catalog(directory / "catalog.db");
        catalog.initialize();

        ASSERT_NO_THROW(romm::synchronize_catalog(catalog, api));

        EXPECT_EQ(catalog.stats().at("files"), 1);
        EXPECT_EQ(catalog.stats().at("firmware_files"), 1);
    }
}

TEST_F(CatalogSyncTest, SyncsTheGamesWhenTheServerCannotListFirmware) {
    const auto api = server_with_firmware("{}", 500);
    Catalog catalog(directory / "catalog.db");
    catalog.initialize();

    ASSERT_NO_THROW(romm::synchronize_catalog(catalog, api));

    EXPECT_EQ(catalog.stats().at("files"), 1);
    EXPECT_EQ(catalog.stats().at("firmware_files"), 0);
}

TEST_F(CatalogSyncTest, KeepsTheStoredCatalogWhenTheFirmwareListIsCutOff) {
    Catalog catalog(directory / "catalog.db");
    catalog.initialize();
    romm::synchronize_catalog(catalog, server_with_firmware(list_of(GAMECUBE_FIRMWARE, "{}")));
    ASSERT_EQ(catalog.stats().at("firmware_files"), 1);
    const RomMApi cut_off("https://example.invalid", "test", "password",
                          [](const auto& url, const auto&, const auto&) {
                              if (url.find("/api/firmware") != std::string::npos)
                                  throw romm::HttpError("Connection lost");
                              return response(GAMECUBE_PAGE);
                          });

    EXPECT_THROW(romm::synchronize_catalog(catalog, cut_off), romm::HttpError);

    EXPECT_EQ(catalog.stats().at("firmware_files"), 1);
}

TEST_F(CatalogSyncTest, SkipsPlatformsItCannotPlaceFirmwareFor) {
    const auto api = server_with_firmware(
        list_of(PLAYSTATION_FIRMWARE, GAMECUBE_FIRMWARE), 200,
        R"([{"id":7,"slug":"ngc","fs_slug":"gc"},{"id":9,"slug":"psx","fs_slug":"a/b"},
            {"id":10,"slug":"x","fs_slug":null},{"slug":"y"}])");
    Catalog catalog(directory / "catalog.db");
    catalog.initialize();

    ASSERT_NO_THROW(romm::synchronize_catalog(catalog, api));

    EXPECT_EQ(catalog.stats().at("files"), 1);
    EXPECT_EQ(catalog.stats().at("firmware_files"), 1);
}

TEST_F(CatalogSyncTest, RejectedCredentialsStillFailTheSync) {
    const auto api = server_with_firmware("{}", 401);
    Catalog catalog(directory / "catalog.db");
    catalog.initialize();

    EXPECT_THROW(romm::synchronize_catalog(catalog, api), romm::AuthenticationError);
}

TEST_F(CatalogSyncTest, KeepsTheStoredFirmwareWhenTheServerCannotListIt) {
    const auto firmware = list_of(GAMECUBE_FIRMWARE, PLAYSTATION_FIRMWARE);
    Catalog catalog(directory / "catalog.db");
    catalog.initialize();
    romm::synchronize_catalog(catalog, server_with_firmware(firmware));
    const auto stored = catalog.list_files();
    ASSERT_EQ(catalog.stats().at("firmware_files"), 2);

    // Answers with an error, with something other than a list, and with no JSON at all.
    for (const auto& api : {server_with_firmware("{}", 500), server_with_firmware("{}"),
                            server_with_firmware("<html>")}) {
        ASSERT_NO_THROW(romm::synchronize_catalog(catalog, api));

        EXPECT_EQ(catalog.list_files(), stored);
        EXPECT_EQ(catalog.get_info("firmware_count"), "2");
    }
}

TEST_F(CatalogSyncTest, RemovesTheStoredFirmwareWhenTheServerHasNone) {
    Catalog catalog(directory / "catalog.db");
    catalog.initialize();
    romm::synchronize_catalog(catalog, server_with_firmware(list_of(GAMECUBE_FIRMWARE, "{}")));
    ASSERT_EQ(catalog.stats().at("firmware_files"), 1);

    romm::synchronize_catalog(catalog, server_with_firmware("[]"));

    EXPECT_EQ(catalog.stats().at("files"), 1);
    EXPECT_EQ(catalog.stats().at("firmware_files"), 0);
}

TEST_F(CatalogSyncTest, TakesTheFirmwareForANewCatalogFromTheCurrentOne) {
    Catalog current(directory / "catalog.db");
    current.initialize();
    romm::synchronize_catalog(current, server_with_firmware(list_of(GAMECUBE_FIRMWARE, "{}")));
    Catalog refreshed(directory / "refreshed.db");
    refreshed.initialize();

    romm::synchronize_catalog(refreshed, server_with_firmware("{}", 500), 100, &current);

    EXPECT_EQ(refreshed.list_files(), current.list_files());
    EXPECT_EQ(refreshed.stats().at("firmware_files"), 1);
}
