#include "catalog.hpp"
#include "virtual_library.hpp"

#include <gtest/gtest.h>
#include <sqlite3.h>
#include <openssl/rand.h>

#include <filesystem>
#include <memory>
#include <stdexcept>
#include <cstdint>

namespace {

class CatalogTest : public testing::Test {
  protected:
    std::filesystem::path directory;
    std::filesystem::path database;

    void SetUp() override {
        unsigned char bytes[16];

        ASSERT_EQ(RAND_bytes(bytes, sizeof(bytes)), 1);

        std::string suffix;
        constexpr char hex[] = "0123456789abcdef";

        for (auto byte : bytes) {
            suffix += hex[byte >> 4];
            suffix += hex[byte & 15];
        }

        directory = std::filesystem::temp_directory_path() / ("romm-catalog-test-" + suffix);

        ASSERT_TRUE(std::filesystem::create_directory(directory));

        database = directory / "catalog.db";
    }

    void TearDown() override {
        if (!directory.empty()) {
            std::error_code ignored;
            std::filesystem::remove_all(directory, ignored);
        }
    }

    void execute(const char* sql) {
        sqlite3* raw = nullptr;

        const auto opened = sqlite3_open(database.u8string().c_str(), &raw);

        std::unique_ptr<sqlite3, decltype(&sqlite3_close)> db(raw, sqlite3_close);

        ASSERT_EQ(opened, SQLITE_OK);

        ASSERT_EQ(sqlite3_exec(db.get(), sql, nullptr, nullptr, nullptr), SQLITE_OK);
    }

    void populate() {
        {
            romm::Catalog catalog(database);
            catalog.initialize();
        }

        execute(R"SQL(
            INSERT INTO roms (
                rom_id, platform_id, platform_slug,
                name, fs_name, size_bytes, available
            ) VALUES
                (1, 10, 'nes', 'Game A', 'a.nes', 1024, 1),
                (2, 20, 'psp', 'Game B', 'b.iso', 5368709120, 1),
                (3, 10, 'nes', 'Missing', 'c.nes', 512, 0),
                (4, 30, 'segacd', 'Multi', 'Multi', 300, 1);

            INSERT INTO files (
                file_id, rom_id, filename,
                full_path, virtual_path, size_bytes
            ) VALUES
                (101, 1, 'a.nes',
                 'roms/nes/a.nes', '/nes/a.nes', 1024),
                (102, 2, 'b.iso',
                 'roms/psp/b.iso', '/psp/b.iso', 5368709120),
                (103, 3, 'c.nes',
                 'roms/nes/c.nes', '/nes/c.nes', 512),
                (104, 4, 'disc.chd',
                 'roms/segacd/Multi/disc.chd',
                 '/segacd/Multi/disc.chd', 250),
                (105, 4, 'game.m3u',
                 'roms/segacd/Multi/game.m3u',
                 '/segacd/Multi/game.m3u', 50);
        )SQL");
    }
};

TEST_F(CatalogTest, EmptyCatalog) {
    romm::Catalog catalog(database);
    catalog.initialize();

    EXPECT_EQ(catalog.stats().at("roms"), 0);
    EXPECT_EQ(catalog.stats().at("files"), 0);
    EXPECT_EQ(catalog.stats().at("platforms"), 0);
    EXPECT_EQ(catalog.stats().at("size_bytes"), 0);
    EXPECT_TRUE(catalog.list_files().empty());
}

TEST_F(CatalogTest, RepeatedInitialization) {
    romm::Catalog catalog(database);

    catalog.initialize();
    catalog.set_info("test", "preserved");
    catalog.initialize();

    ASSERT_TRUE(catalog.get_info("test").has_value());
    EXPECT_EQ(*catalog.get_info("test"), "preserved");
}

TEST_F(CatalogTest, MetadataPersistence) {
    {
        romm::Catalog catalog(database);
        catalog.initialize();
        catalog.set_info("identity", "synthetic");
        catalog.set_info("identity", "updated");
    }

    romm::Catalog catalog(database);
    catalog.initialize();

    ASSERT_TRUE(catalog.get_info("identity").has_value());
    EXPECT_EQ(*catalog.get_info("identity"), "updated");
    EXPECT_FALSE(catalog.get_info("missing").has_value());
}

TEST_F(CatalogTest, RejectsUnsupportedSchema) {
    execute("PRAGMA user_version = 99");

    romm::Catalog catalog(database);

    EXPECT_THROW(catalog.initialize(), std::runtime_error);
}

TEST_F(CatalogTest, Statistics) {
    populate();

    romm::Catalog catalog(database);

    EXPECT_EQ(catalog.stats().at("roms"), 4);
    EXPECT_EQ(catalog.stats().at("files"), 5);
    EXPECT_EQ(catalog.stats().at("platforms"), 3);
    EXPECT_EQ(catalog.stats().at("size_bytes"), 5368710956LL);
}

TEST_F(CatalogTest, ListsAvailableFiles) {
    populate();

    romm::Catalog catalog(database);

    EXPECT_EQ(catalog.list_files().size(), 4u);
}

TEST_F(CatalogTest, FiltersPlatforms) {
    populate();

    romm::Catalog catalog(database);

    const romm::Catalog::Platforms platforms = std::set<std::string>{"nes"};

    const auto files = catalog.list_files(platforms);

    ASSERT_EQ(files.size(), 1u);
    EXPECT_EQ(files[0].at("file_id"), 101);
}

TEST_F(CatalogTest, ListsEachFilesRomName) {
    populate();

    romm::Catalog catalog(database);

    const romm::Catalog::Platforms platforms = std::set<std::string>{"nes"};

    const auto files = catalog.list_files(platforms);

    ASSERT_EQ(files.size(), 1u);
    EXPECT_EQ(files[0].at("rom_name"), "Game A");
}

TEST_F(CatalogTest, EmptyFilterExposesNothing) {
    populate();

    romm::Catalog catalog(database);

    const romm::Catalog::Platforms platforms = std::set<std::string>{};

    EXPECT_TRUE(catalog.list_files(platforms).empty());
}

TEST_F(CatalogTest, LookupEnforcesPlatformFilter) {
    populate();

    romm::Catalog catalog(database);

    const romm::Catalog::Platforms platforms = std::set<std::string>{"nes"};

    EXPECT_TRUE(catalog.lookup("/nes/a.nes", platforms).has_value());

    EXPECT_FALSE(catalog.lookup("/psp/b.iso", platforms).has_value());
}

TEST_F(CatalogTest, ExcludesUnavailableFiles) {
    populate();

    romm::Catalog catalog(database);

    EXPECT_FALSE(catalog.lookup("/nes/c.nes").has_value());
    EXPECT_FALSE(catalog.lookup("/missing").has_value());
}

TEST_F(CatalogTest, PreservesLargeFileSizesAndIdentifiers) {
    populate();

    romm::Catalog catalog(database);

    const auto file = catalog.lookup("/psp/b.iso");

    ASSERT_TRUE(file.has_value());

    EXPECT_EQ(file->at("file_id"), 102);
    EXPECT_EQ(file->at("rom_id"), 2);
    EXPECT_EQ(file->at("size_bytes"), 5368709120LL);
}

TEST_F(CatalogTest, PreservesMultiFilePaths) {
    populate();

    romm::Catalog catalog(database);

    const romm::Catalog::Platforms platforms = std::set<std::string>{"segacd"};

    const auto files = catalog.list_files(platforms);

    ASSERT_EQ(files.size(), 2u);

    EXPECT_EQ(files[0].at("rom_id"), 4);
    EXPECT_EQ(files[1].at("rom_id"), 4);

    EXPECT_EQ(files[0].at("virtual_path"), "/segacd/Multi/disc.chd");

    EXPECT_EQ(files[1].at("virtual_path"), "/segacd/Multi/game.m3u");
}

TEST_F(CatalogTest, LookupUsesBoundParameters) {
    populate();

    romm::Catalog catalog(database);

    EXPECT_FALSE(catalog.lookup("' OR 1=1 --").has_value());

    EXPECT_EQ(catalog.list_files().size(), 4u);
}

const std::string identity_a(64, 'a');
const std::string identity_b(64, 'b');

const std::string timestamp = "2026-11-26T00:00:00+00:00";

romm::Catalog::Json sample_rom() {
    return {{"rom_id", 1},
            {"platform_id", 10},
            {"platform_slug", "nes"},
            {"name", "Synthetic Game"},
            {"fs_name", "game.nes"},
            {"fs_path", nullptr},
            {"full_path", "roms/nes/game.nes"},
            {"size_bytes", 1024},
            {"updated_at", nullptr},
            {"has_multiple_files", false},
            {"has_nested_single_file", false},
            {"available", true}};
}

romm::Catalog::Json sample_file() {
    return {{"file_id", 101},
            {"rom_id", 1},
            {"filename", "game.nes"},
            {"file_path", nullptr},
            {"full_path", "roms/nes/game.nes"},
            {"virtual_path", "/nes/game.nes"},
            {"size_bytes", 1024},
            {"category", nullptr},
            {"last_modified", nullptr},
            {"updated_at", nullptr},
            {"md5_hash", nullptr},
            {"sha1_hash", nullptr},
            {"crc_hash", nullptr},
            {"chd_sha1_hash", nullptr}};
}

TEST_F(CatalogTest, TransactionalReplacement) {
    romm::Catalog catalog(database);
    catalog.initialize();

    catalog.replace(romm::Catalog::Json::array({sample_rom()}),
                    romm::Catalog::Json::array({sample_file()}), identity_a, timestamp);

    EXPECT_EQ(catalog.stats().at("roms"), 1);
    EXPECT_EQ(catalog.stats().at("files"), 1);
    EXPECT_EQ(catalog.stats().at("size_bytes"), 1024);

    ASSERT_TRUE(catalog.get_info("identity").has_value());
    EXPECT_EQ(*catalog.get_info("identity"), identity_a);

    ASSERT_TRUE(catalog.get_info("last_sync").has_value());
    EXPECT_EQ(*catalog.get_info("last_sync"), timestamp);

    EXPECT_TRUE(catalog.lookup("/nes/game.nes").has_value());
}

TEST_F(CatalogTest, ReplacementRemovesOldRecords) {
    populate();

    romm::Catalog catalog(database);

    catalog.replace(romm::Catalog::Json::array({sample_rom()}),
                    romm::Catalog::Json::array({sample_file()}), identity_a, timestamp);

    EXPECT_EQ(catalog.stats().at("roms"), 1);
    EXPECT_EQ(catalog.stats().at("files"), 1);

    EXPECT_FALSE(catalog.lookup("/psp/b.iso").has_value());
    EXPECT_TRUE(catalog.lookup("/nes/game.nes").has_value());
}

TEST_F(CatalogTest, DuplicateRomRollsBack) {
    populate();

    romm::Catalog catalog(database);

    const auto before = catalog.list_files();

    EXPECT_THROW(catalog.replace(romm::Catalog::Json::array({sample_rom(), sample_rom()}),
                                 romm::Catalog::Json::array({sample_file()}), identity_a,
                                 timestamp),
                 std::runtime_error);

    EXPECT_EQ(catalog.list_files(), before);
    EXPECT_FALSE(catalog.get_info("identity").has_value());
}

TEST_F(CatalogTest, DuplicateFileRollsBack) {
    populate();

    romm::Catalog catalog(database);

    const auto before = catalog.list_files();

    EXPECT_THROW(catalog.replace(romm::Catalog::Json::array({sample_rom()}),
                                 romm::Catalog::Json::array({sample_file(), sample_file()}),
                                 identity_a, timestamp),
                 std::runtime_error);

    EXPECT_EQ(catalog.list_files(), before);
}

TEST_F(CatalogTest, DuplicateVirtualPathRollsBack) {
    populate();

    romm::Catalog catalog(database);

    const auto before = catalog.list_files();

    auto second = sample_file();
    second["file_id"] = 102;

    EXPECT_THROW(catalog.replace(romm::Catalog::Json::array({sample_rom()}),
                                 romm::Catalog::Json::array({sample_file(), second}), identity_a,
                                 timestamp),
                 std::runtime_error);

    EXPECT_EQ(catalog.list_files(), before);
}

TEST_F(CatalogTest, InvalidParentRollsBack) {
    populate();

    romm::Catalog catalog(database);

    const auto before = catalog.list_files();

    auto file = sample_file();
    file["rom_id"] = 999;

    EXPECT_THROW(catalog.replace(romm::Catalog::Json::array({sample_rom()}),
                                 romm::Catalog::Json::array({file}), identity_a, timestamp),
                 std::runtime_error);

    EXPECT_EQ(catalog.list_files(), before);
}

TEST_F(CatalogTest, RejectsDifferentAccountIdentity) {
    romm::Catalog catalog(database);
    catalog.initialize();

    catalog.replace(romm::Catalog::Json::array({sample_rom()}),
                    romm::Catalog::Json::array({sample_file()}), identity_a, timestamp);

    const auto before = catalog.list_files();

    EXPECT_THROW(catalog.replace(romm::Catalog::Json::array({sample_rom()}),
                                 romm::Catalog::Json::array({sample_file()}), identity_b,
                                 timestamp),
                 std::runtime_error);

    EXPECT_EQ(catalog.list_files(), before);
    EXPECT_EQ(*catalog.get_info("identity"), identity_a);
}

TEST_F(CatalogTest, EmptyReplacement) {
    populate();

    romm::Catalog catalog(database);

    catalog.replace(romm::Catalog::Json::array(), romm::Catalog::Json::array(), identity_a,
                    timestamp);

    EXPECT_EQ(catalog.stats().at("roms"), 0);
    EXPECT_EQ(catalog.stats().at("files"), 0);
    EXPECT_TRUE(catalog.list_files().empty());
}

TEST_F(CatalogTest, RejectsIntegerOverflow) {
    populate();

    romm::Catalog catalog(database);

    const auto before = catalog.list_files();

    auto file = sample_file();
    file["size_bytes"] = std::uint64_t(-1);

    EXPECT_THROW(catalog.replace(romm::Catalog::Json::array({sample_rom()}),
                                 romm::Catalog::Json::array({file}), identity_a, timestamp),
                 std::runtime_error);

    EXPECT_EQ(catalog.list_files(), before);
}

TEST_F(CatalogTest, FailedRefreshPreservesMetadata) {
    romm::Catalog catalog(database);
    catalog.initialize();

    catalog.replace(romm::Catalog::Json::array({sample_rom()}),
                    romm::Catalog::Json::array({sample_file()}), identity_a, timestamp);

    EXPECT_THROW(catalog.replace(romm::Catalog::Json::array({sample_rom(), sample_rom()}),
                                 romm::Catalog::Json::array({sample_file()}), identity_a,
                                 "2026-11-27T00:00:00+00:00"),
                 std::runtime_error);

    EXPECT_EQ(*catalog.get_info("last_sync"), timestamp);
    EXPECT_EQ(*catalog.get_info("rom_count"), "1");
    EXPECT_EQ(*catalog.get_info("file_count"), "1");
    EXPECT_EQ(*catalog.get_info("total_bytes"), "1024");
}

TEST_F(CatalogTest, VirtualLibraryFiltersAndHandles) {
    populate();
    romm::Catalog catalog(database);
    romm::RomMApi api("https://example.invalid", "test", "test");
    romm::RequestScheduler scheduler;
    romm::BlockCache cache(api, scheduler, 4, 8);
    romm::ProgressiveDownloader downloader(cache);
    romm::VirtualLibrary library(catalog, cache, downloader, {}, std::set<std::string>{"nes"});
    ASSERT_EQ(library.list_files().size(), 1u);
    EXPECT_THROW(library.open_file(102), std::out_of_range);
    EXPECT_THROW(library.open_file(103), std::out_of_range);
    auto a = library.open_file(101), b = library.open("/nes/a.nes");
    EXPECT_NE(a, b);
    EXPECT_FALSE(library.idle());
    EXPECT_TRUE(library.read_at(a, 1024, 1).empty());
    library.close_file(a);
    EXPECT_THROW(library.read_at(a, 0, 1), romm::InvalidHandle);
    EXPECT_THROW(library.close_file(a), romm::InvalidHandle);
    library.close_file(b);
    EXPECT_TRUE(library.idle());
    library.shutdown();
    EXPECT_THROW(library.open_file(101), std::logic_error);
}
TEST_F(CatalogTest, VirtualLibraryReadsByFileIdentifier) {
    populate();
    romm::Catalog catalog(database);
    romm::RomMApi api("https://example.invalid", "test", "test",
                      [](const std::string& url, const std::map<std::string, std::string>& headers,
                         const romm::HttpOptions&) {
                          EXPECT_NE(url.find("/101/files/content/a.nes"), std::string::npos);
                          EXPECT_EQ(headers.at("Range"), "bytes=0-3");
                          romm::HttpResponse r;
                          r.status = 206;
                          r.headers["etag"] = "\"test\"";
                          r.headers["content-range"] = "bytes 0-3/1024";
                          r.body = {1, 2, 3, 4};
                          return r;
                      });
    romm::RequestScheduler scheduler;
    romm::BlockCache cache(api, scheduler, 4, 8);
    romm::ProgressiveDownloader downloader(cache);
    romm::VirtualLibrary library(catalog, cache, downloader);
    auto h = library.open_file(101);
    EXPECT_EQ(library.read_at(h, 1, 2), (romm::BlockCache::Bytes{2, 3}));
    library.close_file(h);
}
namespace {
// A server for file 101 (1024 bytes) that counts requests.
romm::RomMApi counting_api(std::atomic<unsigned>& requests) {
    return romm::RomMApi("https://example.invalid", "test", "test",
                         [&requests](const std::string&,
                                     const std::map<std::string, std::string>& headers,
                                     const romm::HttpOptions&) {
                             ++requests;
                             auto range = headers.at("Range").substr(6);
                             auto dash = range.find('-');
                             auto start = std::stoull(range.substr(0, dash)),
                                  end = std::stoull(range.substr(dash + 1));
                             romm::HttpResponse r;
                             r.status = 206;
                             r.headers["etag"] = "\"test\"";
                             r.headers["content-range"] = "bytes " + range + "/1024";
                             r.body.assign(end - start + 1, 0);
                             return r;
                         });
}
bool wait_until_idle(romm::ProgressiveDownloader& downloader) {
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (!downloader.idle() && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    return downloader.idle();
}
} // namespace
TEST_F(CatalogTest, VirtualLibraryDownloadsThePlayedGameAsSoonAsItOpens) {
    populate();
    romm::Catalog catalog(database);
    std::atomic<unsigned> requests{0};
    auto api = counting_api(requests);
    romm::RequestScheduler scheduler;
    romm::BlockCache cache(api, scheduler, 4, 4096);
    romm::ProgressiveDownloader downloader(cache);
    romm::VirtualLibrary library(catalog, cache, downloader);
    library.prefetch(101);
    auto h = library.open_file(101);
    ASSERT_TRUE(wait_until_idle(downloader));
    EXPECT_TRUE(cache.contains({101, 255}));
    library.close_file(h);
}
TEST_F(CatalogTest, VirtualLibraryDownloadsThePlayedGameWhenItIsAlreadyOpen) {
    populate();
    romm::Catalog catalog(database);
    std::atomic<unsigned> requests{0};
    auto api = counting_api(requests);
    romm::RequestScheduler scheduler;
    romm::BlockCache cache(api, scheduler, 4, 4096);
    romm::ProgressiveDownloader downloader(cache);
    romm::VirtualLibrary library(catalog, cache, downloader);
    auto h = library.open_file(101);
    library.prefetch(101);
    ASSERT_TRUE(wait_until_idle(downloader));
    EXPECT_TRUE(cache.contains({101, 255}));
    library.close_file(h);
}
TEST_F(CatalogTest, VirtualLibraryLeavesOtherGamesToTheReadThresholds) {
    populate();
    romm::Catalog catalog(database);
    std::atomic<unsigned> requests{0};
    auto api = counting_api(requests);
    romm::RequestScheduler scheduler;
    romm::BlockCache cache(api, scheduler, 4, 4096);
    romm::ProgressiveDownloader downloader(cache);
    romm::VirtualLibrary library(catalog, cache, downloader);
    library.prefetch(102);
    auto h = library.open_file(101);
    EXPECT_TRUE(downloader.idle());
    EXPECT_EQ(requests.load(), 0u);
    library.close_file(h);
}
TEST_F(CatalogTest, VirtualLibraryEmptyFilter) {
    populate();
    romm::Catalog catalog(database);
    romm::RomMApi api("https://example.invalid", "test", "test");
    romm::RequestScheduler scheduler;
    romm::BlockCache cache(api, scheduler, 4, 8);
    romm::ProgressiveDownloader downloader(cache);
    romm::VirtualLibrary library(catalog, cache, downloader, {}, std::set<std::string>{});
    EXPECT_TRUE(library.list_files().empty());
    EXPECT_THROW(library.open_file(101), std::out_of_range);
}
} // namespace
