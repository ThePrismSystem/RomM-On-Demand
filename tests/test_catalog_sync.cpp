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

// Answers like a RomM server with one GameCube game and the given firmware.
RomMApi server_with_firmware(const std::string& firmware, long status = 200) {
    return RomMApi("https://example.invalid", "test", "password",
                   [=](const auto& url, const auto&, const auto&) {
                       if (url.find("/api/firmware") != std::string::npos) {
                           auto result = response(firmware);
                           result.status = status;
                           return result;
                       }
                       if (url.find("/api/platforms") != std::string::npos)
                           return response(R"([{"id":7,"slug":"ngc","fs_slug":"gc"},
                                               {"id":9,"slug":"psx","fs_slug":"psx"}])");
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

TEST(PlatformSelection, MatchesRomMSlugOrFolderName) {
    const auto platforms = Catalog::Json::parse(R"([
        {"id":7,"slug":"ngc","fs_slug":"gc"},
        {"id":8,"slug":"wii","fs_slug":"wii"},
        {"id":9,"slug":"nes","fs_slug":"nes"},
        {"id":11,"slug":"unknown","fs_slug":"ngc"}])");

    const auto selection = romm::select_platforms(platforms, {"ngc", "wii"});

    EXPECT_EQ(selection.ids, (std::vector<std::uint64_t>{7, 8, 11}));
    EXPECT_EQ(selection.folders, (std::set<std::string>{"gc", "ngc", "wii"}));
}

TEST(PlatformSelection, SelectsNothingWhenNoPlatformMatches) {
    const auto platforms = Catalog::Json::parse(R"([{"id":9,"slug":"nes","fs_slug":"nes"}])");

    const auto selection = romm::select_platforms(platforms, {"ngc"});

    EXPECT_TRUE(selection.ids.empty());
    EXPECT_TRUE(selection.folders.empty());
}

TEST(PlatformSelection, RejectsMalformedPlatformList) {
    EXPECT_THROW(romm::select_platforms(Catalog::Json::object(), {"ngc"}), std::runtime_error);
}

TEST_F(CatalogSyncTest, DownloadsOnlyTheSelectedPlatforms) {
    std::vector<std::string> urls;
    RomMApi api("https://example.invalid", "test", "password",
                [&](const auto& url, const auto&, const auto&) {
                    if (url.find("/api/firmware") != std::string::npos)
                        return response("[]");
                    urls.push_back(url);
                    return response(GAMECUBE_PAGE);
                });
    Catalog catalog(directory / "catalog.db");
    catalog.initialize();

    romm::synchronize_catalog(catalog, api, 100, std::vector<std::uint64_t>{7, 8});

    ASSERT_EQ(urls.size(), 1u);
    EXPECT_NE(urls[0].find("&platform_ids=7&platform_ids=8"), std::string::npos) << urls[0];
    EXPECT_EQ(catalog.list_files(std::set<std::string>{"gc"}).size(), 1u);
}

TEST_F(CatalogSyncTest, DownloadsNothingWhenNoPlatformIsSelected) {
    RomMApi api("https://example.invalid", "test", "password",
                [](const auto& url, const auto&, const auto&) {
                    ADD_FAILURE() << "unexpected request " << url;
                    return response(GAMECUBE_PAGE);
                });
    Catalog catalog(directory / "catalog.db");
    catalog.initialize();

    romm::synchronize_catalog(catalog, api, 100, std::vector<std::uint64_t>{});

    EXPECT_TRUE(catalog.list_files().empty());
    EXPECT_TRUE(catalog.get_info("last_sync").has_value());
}

TEST_F(CatalogSyncTest, StoresFirmwareOnlyForTheSelectedPlatforms) {
    const auto api = server_with_firmware(list_of(GAMECUBE_FIRMWARE, PLAYSTATION_FIRMWARE));
    Catalog catalog(directory / "catalog.db");
    catalog.initialize();

    romm::synchronize_catalog(catalog, api, 100, std::vector<std::uint64_t>{7});

    EXPECT_TRUE(catalog.lookup("/.firmware/gc/IPL.bin").has_value());
    EXPECT_FALSE(catalog.lookup("/.firmware/psx/scph.bin").has_value());

    romm::synchronize_catalog(catalog, api);

    EXPECT_TRUE(catalog.lookup("/.firmware/psx/scph.bin").has_value());
}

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
    const auto platforms = Catalog::Json::parse(R"([{"id":7,"slug":"ngc","fs_slug":"gc"},
        {"id":9,"slug":"psx","fs_slug":"a/b"},{"id":10,"slug":"x","fs_slug":null},{"slug":"y"}])");
    const auto api = server_with_firmware(list_of(PLAYSTATION_FIRMWARE, GAMECUBE_FIRMWARE));
    Catalog catalog(directory / "catalog.db");
    catalog.initialize();

    ASSERT_NO_THROW(romm::synchronize_catalog(catalog, api, 100, std::nullopt, platforms));

    EXPECT_EQ(catalog.stats().at("files"), 1);
    EXPECT_EQ(catalog.stats().at("firmware_files"), 1);
}

TEST_F(CatalogSyncTest, RemembersWhichPlatformsItHolds) {
    using Ids = std::vector<std::uint64_t>;
    const auto api = server_with_firmware("[]");
    Catalog catalog(directory / "catalog.db");
    catalog.initialize();
    EXPECT_FALSE(romm::holds_platforms(catalog, std::nullopt));
    EXPECT_FALSE(romm::holds_platforms(catalog, Ids{}));

    romm::synchronize_catalog(catalog, api, 100, Ids{9, 7});

    EXPECT_TRUE(romm::holds_platforms(catalog, Ids{7, 9}));
    EXPECT_TRUE(romm::holds_platforms(catalog, Ids{9}));
    EXPECT_FALSE(romm::holds_platforms(catalog, Ids{7, 8}));
    EXPECT_FALSE(romm::holds_platforms(catalog, std::nullopt));

    romm::synchronize_catalog(catalog, api);

    EXPECT_TRUE(romm::holds_platforms(catalog, Ids{8}));
    EXPECT_TRUE(romm::holds_platforms(catalog, std::nullopt));
}

TEST_F(CatalogSyncTest, RejectedCredentialsStillFailTheSync) {
    const auto api = server_with_firmware("{}", 401);
    Catalog catalog(directory / "catalog.db");
    catalog.initialize();

    EXPECT_THROW(romm::synchronize_catalog(catalog, api), romm::AuthenticationError);
}

TEST_F(CatalogSyncTest, KeepsEveryPlayableVersionOfAGame) {
    auto page = Catalog::Json::parse(GAMECUBE_PAGE);
    auto& files = page["items"][0]["files"];
    const auto game = files[0];
    files = Catalog::Json::array();
    std::uint64_t id = 20;
    const std::vector<std::string> categories = {
        "game", "update",      "dlc",       "hack",   "mod",         "demo",       "translation",
        "prototype", "manual", "walkthrough", "patch", "cheat", "soundtrack", "screenshot"};
    for (const auto& category : categories) {
        auto file = game;
        file["id"] = id++;
        file["category"] = category;
        file["file_name"] = category + ".rvz";
        file["full_path"] = "roms/gc/Game.rvz/" + category + ".rvz";
        files.push_back(file);
    }
    const auto body = page.dump();
    RomMApi api("https://example.invalid", "test", "password",
                [&](const auto& url, const auto&, const auto&) {
                    return response(url.find("/api/firmware") != std::string::npos ? "[]" : body);
                });
    Catalog catalog(directory / "catalog.db");
    catalog.initialize();

    romm::synchronize_catalog(catalog, api);

    std::set<std::string> kept;
    for (const auto& file : catalog.list_files())
        kept.insert(file.at("category").get<std::string>());
    EXPECT_EQ(kept, (std::set<std::string>{"game", "update", "dlc", "hack", "mod", "demo",
                                           "translation", "prototype"}));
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

    romm::synchronize_catalog(refreshed, server_with_firmware("{}", 500), 100, std::nullopt,
                              nullptr, &current);

    EXPECT_EQ(refreshed.list_files(), current.list_files());
    EXPECT_EQ(refreshed.stats().at("firmware_files"), 1);
}

TEST_F(CatalogSyncTest, KeepsTheStoredFirmwareOnlyOfTheChosenPlatforms) {
    Catalog catalog(directory / "catalog.db");
    catalog.initialize();
    romm::synchronize_catalog(
        catalog, server_with_firmware(list_of(GAMECUBE_FIRMWARE, PLAYSTATION_FIRMWARE)));
    ASSERT_EQ(catalog.stats().at("firmware_files"), 2);

    romm::synchronize_catalog(catalog, server_with_firmware("{}", 500), 100,
                              std::vector<std::uint64_t>{9});

    const auto kept = catalog.list_firmware();
    ASSERT_EQ(kept.size(), 1u);
    EXPECT_EQ(kept[0].at("filename"), "scph.bin");
}

// Answers with the platform list of one GameCube platform, no firmware and `page`.
RomMApi server_with_page(const std::string& page) {
    return RomMApi("https://example.invalid", "test", "password",
                   [=](const auto& url, const auto&, const auto&) {
                       if (url.find("/api/firmware") != std::string::npos)
                           return response("[]");
                       if (url.find("/api/platforms") != std::string::npos)
                           return response(R"([{"id":7,"slug":"ngc","fs_slug":"gc"}])");
                       return response(page);
                   });
}

TEST_F(CatalogSyncTest, RejectsRomPathsThatLeaveTheLibrary) {
    std::string page = GAMECUBE_PAGE;
    for (std::size_t at; (at = page.find("Game.rvz")) != std::string::npos;)
        page.replace(at, 8, "..");
    Catalog catalog(directory / "catalog.db");
    catalog.initialize();
    try {
        romm::synchronize_catalog(catalog, server_with_page(page));
        ADD_FAILURE() << "the sync accepted ..";
    } catch (const std::runtime_error& e) {
        EXPECT_STREQ(e.what(), "Invalid remote path");
    }
    EXPECT_EQ(catalog.stats().at("files"), 0);
}

TEST_F(CatalogSyncTest, SkipsRomFilesWithBackslashes) {
    // A Windows host reads a backslash as a folder separator; a Linux server can hold one in a
    // file name.
    std::string bad = R"({"id":11,"platform_id":7,"platform_slug":"ngc","platform_fs_slug":"gc",
        "name":"Odd","fs_name":"x.rvz","fs_path":"roms/gc","full_path":"roms/gc/..\\..\\x.rvz",
        "fs_size_bytes":5,"has_file_on_disk":true,"missing_from_fs":false,
        "files":[{"id":21,"rom_id":11,"file_name":"..\\..\\x.rvz","file_path":"roms/gc",
                  "full_path":"roms/gc/..\\..\\x.rvz","file_size_bytes":5}]})";
    std::string page = GAMECUBE_PAGE;
    page.replace(page.find(R"("total":1)"), 9, R"("total":2)");
    page.insert(page.rfind("]}"), "," + bad);
    Catalog catalog(directory / "catalog.db");
    catalog.initialize();
    ASSERT_NO_THROW(romm::synchronize_catalog(catalog, server_with_page(page)));
    const auto files = catalog.list_files();
    ASSERT_EQ(files.size(), 1u);
    EXPECT_EQ(files[0].at("virtual_path"), "/gc/Game.rvz");
}
