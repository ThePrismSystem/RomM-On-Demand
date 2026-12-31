#include "catalog.hpp"
#include "content_id.hpp"
#include "catalog_sync.hpp"
#include "disk_cache.hpp"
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
// Serves the files 101 and 104.
romm::RomMApi counting_api(std::atomic<unsigned>& requests) {
    return romm::RomMApi("https://example.invalid", "test", "test",
                         [&requests](const std::string& url,
                                     const std::map<std::string, std::string>& headers,
                                     const romm::HttpOptions&) {
                             ++requests;
                             const auto size = url.find("/104/") == std::string::npos ? 1024 : 250;
                             auto range = headers.at("Range").substr(6);
                             auto dash = range.find('-');
                             auto start = std::stoull(range.substr(0, dash)),
                                  end = std::stoull(range.substr(dash + 1));
                             romm::HttpResponse r;
                             r.status = 206;
                             r.headers["etag"] = "\"test\"";
                             r.headers["content-range"] = "bytes " + range + "/" + std::to_string(size);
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
TEST_F(CatalogTest, VirtualLibraryStoresWhatThePlayedGameReadsLongest) {
    populate();
    romm::Catalog catalog(database);
    std::atomic<unsigned> requests{0};
    auto api = counting_api(requests);
    romm::RequestScheduler scheduler;
    romm::DiskCache disk(directory, 16, 4);
    romm::BlockCache cache(api, scheduler, 4, 4096, 1, 0, {}, &disk);
    romm::ProgressiveDownloader downloader(cache);
    romm::VirtualLibrary library(catalog, cache, downloader, {{"enabled", false}});
    // Like an app that looks for a game's title.
    auto listing = library.open_file(104);
    library.read_at(listing, 0, 8);
    library.close_file(listing);
    // An emulator may open a game's update before the game.
    library.prefetch(101);
    auto update = library.open_file(104);
    auto game = library.open_file(101);
    library.read_at(game, 0, 1);
    library.read_at(update, 100, 4);
    disk.flush();
    for (std::uint64_t b = 50; b < 54; ++b)
        cache.fetch({{"file_id", 101}, {"filename", "x"}, {"size_bytes", 1024}}, b, true);
    disk.flush();
    EXPECT_TRUE(disk.contains(101, 0));
    EXPECT_TRUE(disk.contains(104, 25));
    EXPECT_FALSE(disk.contains(104, 0));
    EXPECT_FALSE(disk.contains(104, 1));
    library.close_file(game);
    library.close_file(update);
}
TEST_F(CatalogTest, VirtualLibraryStartsAGameWithTheBlocksOfItsLastLaunch) {
    populate();
    romm::Catalog catalog(database);
    std::mutex mutex;
    std::vector<std::string> ranges;
    std::atomic<unsigned> requests{0};
    auto server = counting_api(requests);
    romm::RomMApi api("https://example.invalid", "test", "test",
                      [&](const std::string& url, const std::map<std::string, std::string>& headers,
                          const romm::HttpOptions&) {
                          const std::uint64_t id = url.find("/104/") == std::string::npos ? 101 : 104;
                          const auto range = headers.at("Range");
                          {
                              std::lock_guard<std::mutex> lock(mutex);
                              ranges.push_back(std::to_string(id) + " " + range.substr(6));
                          }
                          return server.content_range(id, "x", headers, {});
                      });
    romm::RequestScheduler scheduler;
    const auto session = [&](const std::function<void(romm::VirtualLibrary&)>& play) {
        ranges.clear();
        romm::BlockCache cache(api, scheduler, 4, 400);
        cache.max_run_bytes = 4;
        romm::ProgressiveDownloader downloader(cache, 1, 1);
        romm::VirtualLibrary library(catalog, cache, downloader, {}, std::nullopt,
                                     directory / "launch");
        play(library);
        EXPECT_TRUE(wait_until_idle(downloader));
    };
    const auto open = [&](romm::VirtualLibrary& library) {
        library.prefetch(101);
        auto update = library.open_file(104);
        auto game = library.open_file(101);
        return std::make_pair(game, update);
    };
    session([&](romm::VirtualLibrary& library) {
        auto files = open(library);
        library.read_at(files.first, 0, 4);
        library.read_at(files.second, 0, 4);
        library.read_at(files.first, 40, 4);
        library.read_at(files.second, 80, 4);
        library.read_at(files.first, 800, 8);
        library.close_file(files.first);
        library.close_file(files.second);
    });
    // A file that is only listed isn't part of any launch.
    session([&](romm::VirtualLibrary& library) {
        auto listing = library.open_file(104);
        library.read_at(listing, 0, 4);
        library.close_file(listing);
    });
    session([&](romm::VirtualLibrary& library) {
        auto files = open(library);
        for (int i = 0; i < 2000; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            std::lock_guard<std::mutex> lock(mutex);
            if (ranges.size() >= 6)
                break;
        }
        std::lock_guard<std::mutex> lock(mutex);
        ASSERT_GE(ranges.size(), 6u);
        EXPECT_EQ(std::vector<std::string>(ranges.begin(), ranges.begin() + 6),
                  (std::vector<std::string>{"101 0-3", "104 0-3", "101 40-43", "104 80-83", "101 800-803",
                                            "101 804-807"}));
        (void)files;
    });
}
namespace {
// Games played from several servers that list the same files in their own way. Each file has 1024
// bytes, with its content's number in the first of them.
class LaunchOnServers : public CatalogTest {
  protected:
    struct Listed {
        std::uint64_t id;
        char content;
        std::string md5 = {};
    };
    // Lists `files` on a server, then plays the first one with the others open: an emulator reads
    // the start of each file, then `reads`, pairs of a file's place in the list and an offset.
    // Returns what was downloaded, as "content offset", without what `play` read itself.
    std::vector<std::string> play(const std::string& server, const std::vector<Listed>& files,
                                  const std::vector<std::pair<std::size_t, std::uint64_t>>& reads,
                                  std::size_t ahead = 0) {
        const auto list = directory / (std::to_string(++servers_) + ".db");
        romm::Catalog catalog(list);
        catalog.initialize();
        auto json = romm::Catalog::Json::array();
        for (const auto& f : files) {
            auto file = sample_file();
            const auto name = std::to_string(f.id) + ".bin";
            file["file_id"] = f.id;
            file["filename"] = name;
            file["file_path"] = "roms/nes";
            file["full_path"] = "roms/nes/" + name;
            file["virtual_path"] = "/nes/" + name;
            file["size_bytes"] = 1024;
            file["md5_hash"] = f.md5.empty() ? romm::Catalog::Json(nullptr) : romm::Catalog::Json(f.md5);
            json.push_back(file);
        }
        catalog.replace(romm::Catalog::Json::array({sample_rom()}), json, identity_a, timestamp);
        std::mutex mutex;
        std::vector<std::string> downloads;
        romm::RomMApi api(server, "test", "test",
                          [&](const std::string& url, const std::map<std::string, std::string>& headers,
                              const romm::HttpOptions&) {
                              const auto* file = &files.front();
                              for (const auto& f : files)
                                  if (url.find("/" + std::to_string(f.id) + "/") != std::string::npos)
                                      file = &f;
                              const auto range = headers.at("Range").substr(6);
                              const auto start = std::stoull(range), end = std::stoull(range.substr(range.find('-') + 1));
                              romm::HttpResponse r;
                              r.status = 206;
                              r.headers["etag"] = "\"test\"";
                              r.headers["content-range"] = "bytes " + range + "/1024";
                              r.body.assign(end - start + 1, 0);
                              if (!start)
                                  r.body[0] = static_cast<std::uint8_t>(file->content);
                              std::lock_guard<std::mutex> lock(mutex);
                              downloads.push_back(file->content + (" " + std::to_string(start)));
                              return r;
                          });
        romm::RequestScheduler scheduler;
        romm::BlockCache cache(api, scheduler, 4, 800);
        cache.max_run_bytes = 4;
        romm::ProgressiveDownloader downloader(cache, 1, 1);
        // Without reading ahead, only a known order downloads anything.
        romm::VirtualLibrary library(catalog, cache, downloader, {{"minimum_read_calls", 1000}},
                                     std::nullopt, directory / "launch");
        library.prefetch(files.front().id);
        std::vector<std::uint64_t> open;
        for (const auto& f : files)
            open.push_back(library.open_file(f.id));
        for (auto h : open)
            library.read_at(h, 0, 4);
        for (const auto& r : reads)
            library.read_at(open.at(r.first), r.second, 4);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(ahead ? 3 : 0);
        const auto found = [&] {
            std::lock_guard<std::mutex> lock(mutex);
            return static_cast<std::size_t>(std::count_if(downloads.begin(), downloads.end(), [](const auto& d) {
                       return std::stoi(d.substr(2)) >= far;
                   })) >= ahead;
        };
        while (!found() && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        for (auto h : open)
            library.close_file(h);
        EXPECT_TRUE(wait_until_idle(downloader));
        std::vector<std::string> out;
        for (const auto& d : downloads)
            if (std::stoi(d.substr(2)) >= far)
                out.push_back(d);
        return out;
    }
    static constexpr int far = 900; // the usual download doesn't get here in time
    const std::string home = "https://home.invalid", away = "https://away.invalid";
    const std::string md5_a = std::string(31, '0') + "a", md5_b = std::string(31, '0') + "b";

  private:
    int servers_ = 0;
};
} // namespace
TEST_F(LaunchOnServers, TheOrderFitsTheSameContentOnAnotherServer) {
    play(home, {{101, 'A'}, {104, 'B'}}, {{0, 960}, {1, 940}, {0, 920}});
    // What the second file has in it turns out a moment later.
    const auto again = play(away, {{7, 'A'}, {3, 'B'}}, {}, 3);
    EXPECT_EQ(std::set<std::string>(again.begin(), again.end()),
              (std::set<std::string>{"A 960", "B 940", "A 920"}));
}
TEST_F(LaunchOnServers, TheOrderFitsAFileWithTheSameHash) {
    play(home, {{101, 'A', md5_a}}, {{0, 960}, {0, 920}});
    EXPECT_EQ(play(away, {{7, 'A', md5_a}}, {}, 2), (std::vector<std::string>{"A 960", "A 920"}));
}
TEST_F(LaunchOnServers, KeepsTheOrderOfAnUpdateThatWasNotOpened) {
    play(home, {{101, 'A'}, {104, 'B'}}, {{0, 960}, {1, 940}});
    play(home, {{101, 'A'}}, {{0, 920}});
    EXPECT_EQ(play(home, {{101, 'A'}, {104, 'B'}}, {}, 3),
              (std::vector<std::string>{"A 920", "A 960", "B 940"}));
}
TEST_F(LaunchOnServers, SurvivesADamagedListOfKnownContent) {
    play(home, {{101, 'A'}}, {{0, 960}, {0, 920}});
    ASSERT_TRUE(std::filesystem::exists(directory / "launch" / "content.json"));
    for (const char* text : {"", "[]", R"({"x": 5})"}) {
        std::ofstream(directory / "launch" / "content.json") << text;
        EXPECT_EQ(play(home, {{101, 'A'}}, {}, 2), (std::vector<std::string>{"A 960", "A 920"})) << text;
    }
}
TEST_F(LaunchOnServers, OtherContentStartsWithoutAnOrder) {
    play(home, {{101, 'A'}}, {{0, 960}, {0, 920}});
    play(home, {{102, 'A', md5_a}}, {{0, 980}});
    const auto other = play(away, {{101, 'C'}}, {});
    EXPECT_EQ(std::count(other.begin(), other.end(), "C 960"), 0);
    const auto hashed = play(away, {{102, 'A', md5_b}}, {});
    EXPECT_EQ(std::count(hashed.begin(), hashed.end(), "A 980"), 0);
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


TEST_F(CatalogTest, FirmwareCatalogUsesIndependentIdentifiers) {
    romm::Catalog catalog(database);
    catalog.initialize();

    auto firmware = romm::Catalog::Json{
        {"file_id", romm::firmware_file_id(101)},
        {"platform_id", 30},
        {"platform_slug", "segacd"},
        {"filename", "bios.bin"},
        {"file_path", "bios/segacd"},
        {"full_path", "bios/segacd/bios.bin"},
        {"virtual_path", "/.firmware/segacd/bios.bin"},
        {"size_bytes", 4},
        {"updated_at", nullptr},
        {"md5_hash", nullptr},
        {"sha1_hash", nullptr},
        {"crc_hash", nullptr}
    };

    catalog.replace(
        romm::Catalog::Json::array({sample_rom()}),
        romm::Catalog::Json::array({sample_file()}),
        identity_a, timestamp,
        romm::Catalog::Json::array({firmware}));

    EXPECT_EQ(catalog.list_files().size(), 2u);
    EXPECT_EQ(catalog.stats().at("roms"), 1);
    EXPECT_EQ(catalog.stats().at("firmware_files"), 1);

    auto bios = catalog.lookup("/.firmware/segacd/bios.bin");

    ASSERT_TRUE(bios.has_value());
    EXPECT_EQ(bios->at("category"), "firmware");
    EXPECT_EQ(bios->at("file_id"), romm::firmware_file_id(101));
    EXPECT_TRUE(bios->at("rom_id").is_null());

    auto game = catalog.lookup("/nes/game.nes");

    ASSERT_TRUE(game.has_value());
    EXPECT_EQ(game->at("file_id"), 101);

    EXPECT_EQ(catalog.list_files(std::set<std::string>{"nes"}).size(), 1u);
    EXPECT_EQ(catalog.list_files(std::set<std::string>{"segacd"}).size(), 1u);

    catalog.replace(
        romm::Catalog::Json::array({sample_rom()}),
        romm::Catalog::Json::array({sample_file()}),
        identity_a, timestamp);

    EXPECT_FALSE(catalog.lookup("/.firmware/segacd/bios.bin").has_value());
}

TEST_F(CatalogTest, MigratingOldCatalogRequiresContentRefresh) {
    {
        romm::Catalog catalog(database);
        catalog.initialize();
        catalog.set_info("identity", identity_a);
        catalog.set_info("last_sync", timestamp);
    }

    execute("PRAGMA user_version = 1");

    romm::Catalog catalog(database);
    catalog.initialize();

    EXPECT_EQ(catalog.get_info("identity"),
              std::optional<std::string>(identity_a));

    EXPECT_FALSE(catalog.get_info("last_sync").has_value());
}

TEST_F(CatalogTest, ListsRomNamesFromACatalogWhoseViewLacksThem) {
    populate();
    execute("DROP VIEW streamable_files");
    execute("CREATE VIEW streamable_files AS SELECT files.*, roms.platform_slug "
            "FROM files JOIN roms USING (rom_id) WHERE roms.available = 1");

    romm::Catalog catalog(database);
    catalog.initialize();

    const auto files = catalog.list_files(std::set<std::string>{"nes"});
    ASSERT_EQ(files.size(), 1u);
    ASSERT_TRUE(files[0].contains("rom_name"));
    EXPECT_EQ(files[0].at("rom_name"), "Game A");
}

TEST_F(CatalogTest, RejectsRomIdentifierInFirmwareNamespace) {
    romm::Catalog catalog(database);
    catalog.initialize();

    auto file = sample_file();
    file["file_id"] = romm::firmware_file_id(101);

    EXPECT_THROW(catalog.replace(
        romm::Catalog::Json::array({sample_rom()}),
        romm::Catalog::Json::array({file}),
        identity_a, timestamp), std::runtime_error);
}


TEST_F(CatalogTest, SynchronizesAndStreamsMixedContent) {
    using Json = romm::Catalog::Json;

    auto rom = Json{
        {"id", 1},
        {"platform_id", 10},
        {"platform_fs_slug", "nes"},
        {"name", "Synthetic Game"},
        {"fs_name", "game"},
        {"fs_size_bytes", 24},
        {"has_file_on_disk", true},
        {"has_multiple_files", true},
        {"files", Json::array()}
    };

    auto add_file = [&](std::uint64_t id, const char* filename,
                        Json category, bool missing = false) {
        rom["files"].push_back({
            {"id", id},
            {"rom_id", 1},
            {"file_name", filename},
            {"full_path", std::string("roms/nes/") + filename},
            {"file_size_bytes", 4},
            {"category", category},
            {"missing_from_fs", missing}
        });
    };

    add_file(101, "game.bin", "game");
    add_file(102, "update.bin", "update");
    add_file(103, "dlc.bin", "dlc");
    add_file(104, "manual.pdf", "manual");
    add_file(105, "missing.bin", "game", true);
    add_file(106, "legacy.bin", nullptr);
    add_file(107, "hack.bin", "hack");
    add_file(108, "mod.bin", "mod");
    add_file(109, "demo.bin", "demo");
    add_file(110, "translation.bin", "translation");
    add_file(111, "prototype.bin", "prototype");
    add_file(112, "patch.bin", "patch");
    add_file(113, "cheat.bin", "cheat");

    const Json page{
        {"items", Json::array({rom})},
        {"total", 1}
    };

    int content_requests = 0;

    romm::RomMApi api("https://example.invalid", "test", "password",
        [&](const auto& url, const auto& headers, const auto&) {
            romm::HttpResponse r;
            r.status = 200;

            std::string body;

            if (url.find("/api/roms?") != std::string::npos) {
                body = page.dump();
            } else if (url == "https://example.invalid/api/firmware") {
                body = R"([{
                    "id":101,"platform_id":30,
                    "file_name":"bios.bin",
                    "file_path":"bios/segacd",
                    "full_path":"bios/segacd/bios.bin",
                    "file_size_bytes":4,
                    "missing_from_fs":false
                }])";
            } else if (url == "https://example.invalid/api/platforms") {
                body = R"([
                    {"id":10,"slug":"nes","fs_slug":"nes"},
                    {"id":30,"slug":"segacd","fs_slug":"segacd"}
                ])";
            } else {
                ++content_requests;
                EXPECT_EQ(headers.at("Range"), "bytes=0-3");

                r.status = 206;
                r.headers["content-range"] = "bytes 0-3/4";
                r.headers["etag"] = R"tag("test")tag";

                if (url == "https://example.invalid/api/firmware/101/content/bios.bin")
                    body = "BIOS";
                else if (url == "https://example.invalid/api/roms/101/files/content/game.bin")
                    body = "GAME";
                else if (url == "https://example.invalid/api/roms/102/files/content/update.bin")
                    body = "UPDT";
                else if (url == "https://example.invalid/api/roms/103/files/content/dlc.bin")
                    body = "DLCP";
                else
                    ADD_FAILURE() << "Unexpected content URL: " << url;
            }

            r.body.assign(body.begin(), body.end());
            return r;
        });

    romm::Catalog catalog(database);
    catalog.initialize();
    romm::synchronize_catalog(catalog, api);

    ASSERT_EQ(catalog.list_files().size(), 10u);

    EXPECT_TRUE(catalog.lookup("/nes/game.bin").has_value());
    EXPECT_TRUE(catalog.lookup("/nes/update.bin").has_value());
    EXPECT_TRUE(catalog.lookup("/nes/dlc.bin").has_value());
    EXPECT_TRUE(catalog.lookup("/nes/legacy.bin").has_value());
    for (const std::string version : {"hack", "mod", "demo", "translation", "prototype"})
        EXPECT_TRUE(catalog.lookup("/nes/" + version + ".bin").has_value()) << version;
    EXPECT_FALSE(catalog.lookup("/nes/manual.pdf").has_value());
    EXPECT_FALSE(catalog.lookup("/nes/patch.bin").has_value());
    EXPECT_FALSE(catalog.lookup("/nes/cheat.bin").has_value());
    EXPECT_FALSE(catalog.lookup("/nes/missing.bin").has_value());

    romm::RequestScheduler scheduler;
    romm::BlockCache cache(api, scheduler, 4, 64);
    romm::ProgressiveDownloader downloader(cache);
    romm::VirtualLibrary library(catalog, cache, downloader);

    EXPECT_EQ(library.list_files().size(), 10u);
    EXPECT_EQ(library.list_files(false).size(), 9u);

    auto game = library.open_file(101);
    auto bios = library.open_file(romm::firmware_file_id(101));

    EXPECT_EQ(library.read_at(game, 0, 4),
              (romm::BlockCache::Bytes{'G','A','M','E'}));

    EXPECT_EQ(library.read_at(bios, 0, 4),
              (romm::BlockCache::Bytes{'B','I','O','S'}));

    EXPECT_EQ(library.read_at(game, 1, 2),
              (romm::BlockCache::Bytes{'A','M'}));

    EXPECT_EQ(library.read_at(bios, 1, 2),
              (romm::BlockCache::Bytes{'I','O'}));

    auto update = library.open_file(102);
    auto dlc = library.open_file(103);

    EXPECT_EQ(library.read_at(update, 0, 4),
              (romm::BlockCache::Bytes{'U','P','D','T'}));

    EXPECT_EQ(library.read_at(dlc, 0, 4),
              (romm::BlockCache::Bytes{'D','L','C','P'}));

    EXPECT_EQ(library.read_at(update, 1, 2),
              (romm::BlockCache::Bytes{'P','D'}));

    EXPECT_EQ(library.read_at(dlc, 1, 2),
              (romm::BlockCache::Bytes{'L','C'}));

    EXPECT_EQ(content_requests, 4);

    library.close_file(update);
    library.close_file(dlc);
    library.close_file(game);
    library.close_file(bios);
}


TEST_F(CatalogTest, FirmwareProgressiveStreamingAndFullCache) {
    const std::string payload = "abcdefghijklmnopqrst";
    const auto id = romm::firmware_file_id(42);

    romm::RomMApi api("https://example.invalid", "test", "password",
        [&](const auto& url, const auto& headers, const auto&) {
            EXPECT_EQ(url,
                "https://example.invalid/api/firmware/42/content/bios.bin");

            const auto range = headers.at("Range").substr(6);
            const auto dash = range.find('-');
            const auto first = std::stoull(range.substr(0, dash));
            const auto last = std::stoull(range.substr(dash + 1));

            romm::HttpResponse r;
            r.status = 206;
            r.headers["etag"] = R"tag("test")tag";
            r.headers["content-range"] = "bytes " + range + "/20";

            const auto data = payload.substr(first, last - first + 1);
            r.body.assign(data.begin(), data.end());
            return r;
        });

    romm::RequestScheduler scheduler;
    romm::BlockCache cache(api, scheduler, 4, 64);
    romm::ProgressiveDownloader downloader(cache, 1, 1);

    const romm::Catalog::Json firmware{
        {"file_id", id},
        {"filename", "bios.bin"},
        {"size_bytes", 20},
        {"md5_hash", "6aa8de45918023095f6e831efe48d00b"}
    };

    downloader.start(firmware);

    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::seconds(5);

    while (!downloader.idle() &&
           std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));

    ASSERT_TRUE(downloader.idle());
    EXPECT_TRUE(cache.verify(firmware));

    EXPECT_EQ(cache.stats().at("cached_bytes"), 20);
    EXPECT_EQ(cache.stats().at("cached_blocks"), 5);

    const auto requests = cache.stats().at("http_requests");

    EXPECT_EQ(cache.read(firmware, 3, 10),
              (romm::BlockCache::Bytes{
                  'd','e','f','g','h','i','j','k','l','m'
              }));

    EXPECT_EQ(cache.stats().at("http_requests"), requests);
}
