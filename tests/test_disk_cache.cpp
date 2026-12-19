#include "disk_cache.hpp"
#include <gtest/gtest.h>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <random>
#include <string>
#include <thread>
#include <utility>
#ifndef _WIN32
#include <unistd.h>
#endif
using namespace romm;
namespace fs = std::filesystem;
namespace {
using Bytes = DiskCache::Bytes;
Bytes bytes(const std::string& s) {
    return Bytes(s.begin(), s.end());
}
std::string text(const std::optional<DiskCache::Block>& b) {
    return b ? std::string(b->data.begin(), b->data.end()) : std::string("<none>");
}
const std::string tag = "\"v1\"";
class DiskCacheTest : public ::testing::Test {
  protected:
    void SetUp() override {
        std::random_device random;
        dir = fs::temp_directory_path() /
              ("romm-disk-" + std::to_string(random()) + "-" + std::to_string(random()));
        fs::create_directories(dir);
    }
    void TearDown() override {
        std::error_code ignored;
        fs::remove_all(dir, ignored);
    }
    // The identity directories currently in the cache folder.
    std::vector<fs::path> entries() const {
        std::vector<fs::path> out;
        auto root = dir / DiskCache::folder;
        if (fs::exists(root))
            for (auto& e : fs::directory_iterator(root))
                if (e.is_directory())
                    out.push_back(e.path());
        return out;
    }
    std::unique_ptr<DiskCache> open(std::uint64_t max = 1024, DiskCache::FreeSpace free = {},
                                    std::size_t pending = 64u << 20) {
        auto cache = std::make_unique<DiskCache>(dir, max, 4, std::move(free), 1ULL << 30, pending);
        cache->attach(file);
        return cache;
    }
    // Leaves a block of the file in storage, as an earlier run of the app does.
    void store(const std::string& data, std::uint64_t block = 0) {
        auto cache = open();
        cache->write(7, block, bytes(data), tag, false);
        cache->flush();
    }
    fs::path dir;
    DiskCache::Json file = {
        {"file_id", 7}, {"size_bytes", 10}, {"updated_at", "2026-01-01T00:00:00"}};
};
} // namespace
TEST_F(DiskCacheTest, StoresAndReadsABlock) {
    auto cache = open();
    cache->write(7, 0, bytes("abcd"), tag, false);
    cache->flush();
    EXPECT_TRUE(cache->contains(7, 0));
    EXPECT_EQ(text(cache->read(7, 0)), "abcd");
    EXPECT_EQ(cache->file_bytes(7), 4u);
    EXPECT_EQ(cache->total_bytes(), 4u);
}
TEST_F(DiskCacheTest, KeepsTheShortLastBlock) {
    auto cache = open();
    cache->write(7, 2, bytes("ij"), tag, false);
    cache->write(7, 1, bytes("efg"), tag, false);
    cache->flush();
    EXPECT_EQ(text(cache->read(7, 2)), "ij");
    EXPECT_FALSE(cache->contains(7, 1));
}
TEST_F(DiskCacheTest, SurvivesARestart) {
    store("abcd");
    auto cache = open();
    cache->flush();
    EXPECT_TRUE(cache->contains(7, 0));
    auto block = cache->read(7, 0);
    EXPECT_EQ(text(block), "abcd");
    EXPECT_EQ(block->tag, tag);
}
TEST_F(DiskCacheTest, DropsDataWhenTheFileChanges) {
    auto cache = open();
    cache->write(7, 0, bytes("abcd"), tag, false);
    cache->flush();
    auto before = entries();
    ASSERT_EQ(before.size(), 1u);
    auto changed = file;
    changed["updated_at"] = "2026-02-01T00:00:00";
    cache->attach(changed);
    EXPECT_FALSE(cache->contains(7, 0));
    EXPECT_FALSE(fs::exists(before[0]));
    EXPECT_EQ(cache->total_bytes(), 0u);
}
TEST_F(DiskCacheTest, EvictsTheBlockReadLongestAgo) {
    auto cache = open(8);
    cache->write(7, 0, bytes("abcd"), tag, false);
    cache->write(7, 1, bytes("efgh"), tag, false);
    cache->flush();
    EXPECT_EQ(text(cache->read(7, 0)), "abcd");
    cache->write(7, 2, bytes("ij"), tag, false);
    cache->flush();
    EXPECT_TRUE(cache->contains(7, 0));
    EXPECT_FALSE(cache->contains(7, 1));
    EXPECT_TRUE(cache->contains(7, 2));
    EXPECT_EQ(cache->total_bytes(), 6u);
}
TEST_F(DiskCacheTest, RestartKeepsTheSizeLimit) {
    {
        auto cache = open(12);
        cache->write(7, 0, bytes("abcd"), tag, false);
        cache->write(7, 1, bytes("efgh"), tag, false);
        cache->write(7, 2, bytes("ij"), tag, false);
        cache->flush();
    }
    auto cache = open(8);
    cache->flush();
    EXPECT_LE(cache->total_bytes(), 8u);
    std::uint64_t on_disk = 0;
    for (auto& e : fs::recursive_directory_iterator(dir / DiskCache::folder))
        if (e.is_regular_file() && e.path().extension() == ".blk")
            on_disk += e.file_size() - DiskCache::checksum_bytes;
    EXPECT_LE(on_disk, 8u);
}
TEST_F(DiskCacheTest, FlushWaitsUntilBlocksOverTheLimitAreDeleted) {
    file["size_bytes"] = 1200;
    {
        auto cache = open(1200);
        for (std::uint64_t block = 0; block < 300; ++block)
            cache->write(7, block, bytes("abcd"), tag, false);
        cache->flush();
        ASSERT_EQ(cache->total_bytes(), 1200u);
    }
    auto cache = open(4);
    cache->flush();
    std::size_t blocks = 0;
    for (auto& e : fs::recursive_directory_iterator(dir / DiskCache::folder))
        blocks += e.path().extension() == ".blk";
    EXPECT_EQ(blocks, 1u);
}
namespace {
// Room for four blocks, next to a game of 25.
class SmallDiskCache : public DiskCacheTest {
  protected:
    std::unique_ptr<DiskCache> small(std::uint64_t max = 16, DiskCache::FreeSpace free = {},
                                     std::size_t pending = 64u << 20) {
        auto cache = open(max, std::move(free), pending);
        cache->attach(game);
        return cache;
    }
    static void write(DiskCache& cache, std::initializer_list<std::uint64_t> blocks,
                      std::uint64_t id = 8) {
        for (auto b : blocks) {
            cache.write(id, b, bytes("abcd"), tag, true);
            cache.flush();
        }
    }
    static std::vector<std::uint64_t> stored(DiskCache& cache, std::uint64_t id = 8) {
        std::vector<std::uint64_t> out;
        for (std::uint64_t b = 0; b < 25; ++b)
            if (cache.contains(id, b))
                out.push_back(b);
        return out;
    }
    using Blocks = std::vector<std::uint64_t>;
    using Rank = DiskCache::Rank;
    DiskCache::Json game = {
        {"file_id", 8}, {"size_bytes", 100}, {"updated_at", "2026-01-01T00:00:00"}};
};
} // namespace
TEST_F(SmallDiskCache, DeletesWhatTheGameNeverReadFirst) {
    auto cache = small();
    write(*cache, {0, 1, 2, 3});
    EXPECT_FALSE(cache->use(8, 0));
    EXPECT_FALSE(cache->use(8, 2));
    write(*cache, {4, 5, 6});
    EXPECT_EQ(stored(*cache), (Blocks{0, 2, 5, 6}));
}
TEST_F(SmallDiskCache, KeepsWhatTheGameReadFromUnreadBlocks) {
    auto cache = small();
    write(*cache, {0, 1, 2, 3});
    for (auto b : {1, 0, 2, 3})
        cache->use(8, b);
    write(*cache, {4});
    EXPECT_EQ(stored(*cache), (Blocks{0, 1, 2, 3}));
    EXPECT_TRUE(cache->use(8, 4));
    write(*cache, {4});
    EXPECT_EQ(stored(*cache), (Blocks{0, 2, 3, 4}));
}
TEST_F(SmallDiskCache, KeepsTheLaunchLongest) {
    auto cache = small();
    write(*cache, {0, 1, 2, 3});
    for (auto b : {0, 1, 2})
        cache->use(8, b, Rank::launch);
    cache->use(8, 0); // doesn't lower it
    cache->use(8, 3);
    for (auto b : {4, 5}) {
        cache->use(8, b);
        write(*cache, {static_cast<std::uint64_t>(b)});
    }
    EXPECT_EQ(stored(*cache), (Blocks{0, 1, 2, 5}));
}
TEST_F(SmallDiskCache, RemembersWhatWasReadAcrossRestarts) {
    {
        auto cache = small();
        write(*cache, {0, 1, 2, 3});
        cache->use(8, 1);
    }
    {
        // Also before the game is opened.
        auto cache = open(4);
        cache->flush();
        EXPECT_EQ(cache->file_bytes(8), 4u);
        cache->attach(game);
        EXPECT_EQ(stored(*cache), (Blocks{1}));
    }
    auto cache = small(8);
    write(*cache, {4, 5});
    EXPECT_EQ(stored(*cache), (Blocks{1, 5}));
}
TEST_F(SmallDiskCache, RemembersWhatWasReadBeforeItWasStored) {
    {
        auto cache = small();
        EXPECT_TRUE(cache->use(8, 2));
        write(*cache, {2, 3});
    }
    auto cache = small(4);
    cache->flush();
    EXPECT_EQ(stored(*cache), (Blocks{2}));
}
TEST_F(SmallDiskCache, KeepsTheLaunchOfTheLastSessionsOnly) {
    auto cache = small();
    write(*cache, {0, 1, 2, 3});
    for (auto b : {0, 1})
        cache->use(8, b, Rank::launch);
    cache->launch(8, {1, 2});
    for (auto b : {4, 5}) {
        cache->use(8, b);
        write(*cache, {static_cast<std::uint64_t>(b)});
    }
    // 3 was never read; 0 was, but is no part of the launch any more.
    EXPECT_EQ(stored(*cache), (Blocks{1, 2, 4, 5}));
}
TEST_F(SmallDiskCache, AGameThatFitsReplacesOthers) {
    auto cache = small(12);
    write(*cache, {0, 1, 2});
    for (auto b : {0, 1, 2})
        cache->use(8, b, Rank::launch);
    cache->write(7, 0, bytes("abcd"), tag, true);
    cache->write(7, 1, bytes("efgh"), tag, true);
    cache->write(7, 2, bytes("ij"), tag, true);
    cache->flush();
    EXPECT_EQ(stored(*cache, 7), (Blocks{0, 1, 2}));
    EXPECT_TRUE(stored(*cache).empty());
}
TEST_F(SmallDiskCache, ForgetsWhatWasReadOfAnotherVersion) {
    auto cache = small(8);
    write(*cache, {0, 1});
    cache->use(8, 0);
    cache->write(8, 0, bytes("ABCD"), "\"v2\"", true);
    cache->write(8, 1, bytes("EFGH"), "\"v2\"", true);
    cache->write(8, 2, bytes("IJKL"), "\"v2\"", true);
    cache->flush();
    EXPECT_EQ(stored(*cache), (Blocks{1, 2}));
}
TEST_F(SmallDiskCache, AFullQueueMakesRoomForWhatTheGameRead) {
    std::promise<void> hold;
    auto released = hold.get_future().share();
    std::atomic<bool> waiting{false}, armed{false};
    auto cache = small(
        1024,
        [&](const fs::path&) {
            if (armed) {
                waiting = true;
                released.wait();
            }
            return 2ULL << 30;
        },
        12);
    cache->flush();
    armed = true;
    cache->write(8, 0, bytes("abcd"), tag, true);
    while (!waiting)
        std::this_thread::yield();
    cache->write(8, 1, bytes("abcd"), tag, true);
    cache->write(8, 2, bytes("abcd"), tag, true);
    EXPECT_FALSE(cache->use(8, 1)); // queued
    EXPECT_TRUE(cache->use(8, 9));
    cache->write(8, 9, bytes("abcd"), tag, false);
    // Nothing left to drop: the game doesn't wait for the drive.
    cache->use(8, 10);
    cache->write(8, 10, bytes("abcd"), tag, false);
    armed = false;
    hold.set_value();
    cache->flush();
    EXPECT_EQ(stored(*cache), (Blocks{0, 1, 9}));
}
TEST_F(SmallDiskCache, IgnoresUseItCannotPlace) {
    auto cache = small();
    EXPECT_FALSE(cache->use(8, 25));
    EXPECT_FALSE(cache->use(99, 0));
    std::ofstream(entries().empty() ? dir / "x" : entries()[0] / "ranks") << "damaged";
    EXPECT_TRUE(cache->use(8, 0));
}
TEST_F(DiskCacheTest, IgnoresHalfWrittenBlocks) {
    fs::path entry;
    {
        auto cache = open();
        cache->write(7, 0, bytes("abcd"), tag, false);
        cache->flush();
        entry = entries().at(0);
    }
    std::ofstream(entry / "1.blk.tmp") << "efgh";
    std::ofstream(entry / "2.blk") << "i";
    std::ofstream(entry / "x.blk") << "abcd";
    auto cache = open();
    cache->flush();
    EXPECT_TRUE(cache->contains(7, 0));
    EXPECT_FALSE(cache->contains(7, 1));
    EXPECT_FALSE(cache->contains(7, 2));
    EXPECT_FALSE(fs::exists(entry / "1.blk.tmp"));
    EXPECT_FALSE(fs::exists(entry / "2.blk"));
    EXPECT_FALSE(fs::exists(entry / "x.blk"));
}
TEST_F(DiskCacheTest, StopsWritingWhenTheDriveIsNearlyFull) {
    auto cache = open(1024, [](const fs::path&) { return (1ULL << 30) - 1; });
    cache->write(7, 0, bytes("abcd"), tag, false);
    cache->flush();
    EXPECT_FALSE(cache->contains(7, 0));
    EXPECT_EQ(cache->total_bytes(), 0u);
}
TEST_F(DiskCacheTest, UnusableDirectoryDisablesTheCache) {
    auto blocker = dir / "not-a-directory";
    std::ofstream(blocker) << "x";
    DiskCache cache(blocker, 1024, 4);
    cache.attach(file);
    EXPECT_FALSE(cache.usable());
    cache.write(7, 0, bytes("abcd"), tag, false);
    cache.flush();
    EXPECT_FALSE(cache.contains(7, 0));
    EXPECT_FALSE(cache.read(7, 0).has_value());
}
TEST_F(DiskCacheTest, DropsForegroundWritesWhenTheQueueIsFull) {
    std::promise<void> entered, release;
    auto released = release.get_future().share();
    std::atomic<int> calls{0};
    auto cache = open(
        1024,
        [&](const fs::path&) {
            if (++calls == 3) { // opening and indexing measure the drive too
                entered.set_value();
                released.wait();
            }
            return std::uint64_t{1} << 40;
        },
        4);
    cache->write(7, 0, bytes("abcd"), tag, false);
    entered.get_future().wait();
    auto started = std::chrono::steady_clock::now();
    cache->write(7, 1, bytes("efgh"), tag, false);
    EXPECT_LT(std::chrono::steady_clock::now() - started, std::chrono::seconds(1));
    release.set_value();
    cache->flush();
    EXPECT_TRUE(cache->contains(7, 0));
    EXPECT_FALSE(cache->contains(7, 1));
}
TEST_F(DiskCacheTest, DataWithANewTagReplacesWhatIsStored) {
    auto cache = open();
    cache->write(7, 0, bytes("abcd"), "a", false);
    cache->write(7, 1, bytes("efgh"), "a", false);
    cache->flush();
    EXPECT_TRUE(cache->contains(7, 0));
    cache->write(7, 1, bytes("EFGH"), "b", false);
    EXPECT_FALSE(cache->contains(7, 0));
    cache->flush();
    auto block = cache->read(7, 1);
    EXPECT_EQ(text(block), "EFGH");
    EXPECT_EQ(block->tag, "b");
    EXPECT_EQ(cache->total_bytes(), 4u);
}
TEST_F(DiskCacheTest, RemoveDropsOneFile) {
    auto cache = open();
    auto other = file;
    other["file_id"] = 8;
    cache->attach(other);
    cache->write(7, 0, bytes("abcd"), tag, false);
    cache->write(8, 0, bytes("wxyz"), tag, false);
    cache->flush();
    cache->remove(7);
    EXPECT_FALSE(cache->contains(7, 0));
    EXPECT_EQ(text(cache->read(8, 0)), "wxyz");
    EXPECT_EQ(cache->total_bytes(), 4u);
}
TEST_F(DiskCacheTest, ClearDeletesOnlyItsOwnFolder) {
    std::ofstream(dir / "keep.txt") << "keep";
    auto cache = open();
    cache->write(7, 0, bytes("abcd"), tag, false);
    cache->flush();
    EXPECT_TRUE(cache->clear());
    EXPECT_FALSE(cache->contains(7, 0));
    EXPECT_EQ(cache->total_bytes(), 0u);
    EXPECT_TRUE(fs::exists(dir / "keep.txt"));
    cache->write(7, 0, bytes("abcd"), tag, false);
    cache->flush();
    EXPECT_TRUE(cache->contains(7, 0));
}
TEST_F(DiskCacheTest, EraseDirectoryRemovesTheCacheFolder) {
    std::ofstream(dir / "keep.txt") << "keep";
    store("abcd");
    EXPECT_TRUE(DiskCache::erase_directory(dir));
    EXPECT_FALSE(fs::exists(dir / DiskCache::folder));
    EXPECT_TRUE(fs::exists(dir / "keep.txt"));
}
TEST_F(DiskCacheTest, KeepsDataWhenOnlyTheCatalogRowWasTouched) {
    file["last_modified"] = "2025-06-01T00:00:00";
    auto cache = open();
    cache->write(7, 0, bytes("abcd"), tag, false);
    cache->flush();
    auto rescanned = file;
    rescanned["updated_at"] = "2026-03-01T00:00:00";
    cache->attach(rescanned);
    EXPECT_TRUE(cache->contains(7, 0));
    auto replaced = rescanned;
    replaced["last_modified"] = "2026-03-01T00:00:00";
    cache->attach(replaced);
    EXPECT_FALSE(cache->contains(7, 0));
}
// A cache whose writer thread waits before it indexes what is stored.
struct Indexing {
    explicit Indexing(const fs::path& dir)
        : cache(dir, 1024, 4, [this](const fs::path&) {
              if (std::this_thread::get_id() != opener)
                  released.wait();
              return ~std::uint64_t{0};
          }) {}
    ~Indexing() {
        finish();
    }
    void finish() {
        if (!std::exchange(finished, true))
            release.set_value();
    }
    const std::thread::id opener = std::this_thread::get_id();
    bool finished = false;
    std::promise<void> release;
    std::shared_future<void> released = release.get_future().share();
    DiskCache cache;
};
TEST_F(DiskCacheTest, ReadsWithoutWaitingForTheIndex) {
    store("abcd");
    Indexing indexing(dir);
    auto& cache = indexing.cache;
    cache.attach(file);
    EXPECT_TRUE(cache.contains(7, 0));
    EXPECT_FALSE(cache.contains(7, 1));
    EXPECT_EQ(text(cache.read(7, 0)), "abcd");
    EXPECT_EQ(text(cache.read(7, 1)), "<none>");
    indexing.finish();
    cache.flush();
    EXPECT_EQ(text(cache.read(7, 0)), "abcd");
    EXPECT_EQ(cache.total_bytes(), 4u);
}
TEST_F(DiskCacheTest, RemovesAFileWithoutWaitingForTheIndex) {
    store("abcd");
    Indexing indexing(dir);
    auto& cache = indexing.cache;
    cache.attach(file);
    cache.remove(7);
    EXPECT_FALSE(cache.read(7, 0).has_value());
    cache.write(7, 1, bytes("efgh"), tag, false);
    indexing.finish();
    cache.flush();
    EXPECT_FALSE(cache.contains(7, 0));
    EXPECT_EQ(text(cache.read(7, 1)), "efgh");
    EXPECT_EQ(cache.total_bytes(), 4u);
}
// A file attached while the index loads still loses the blocks of its older version.
TEST_F(DiskCacheTest, DropsTheOlderVersionOfAFileAttachedWhileIndexing) {
    store("abcd");
    auto old = entries();
    ASSERT_EQ(old.size(), 1u);
    Indexing indexing(dir);
    auto& cache = indexing.cache;
    file["updated_at"] = "2026-02-01T00:00:00";
    cache.attach(file);
    indexing.finish();
    cache.flush();
    EXPECT_FALSE(cache.read(7, 0).has_value());
    EXPECT_FALSE(fs::exists(old[0]));
    EXPECT_EQ(cache.total_bytes(), 0u);
}
TEST_F(DiskCacheTest, ClosingDropsQueuedBlocks) {
    std::promise<void> entered, release;
    auto released = release.get_future().share();
    std::atomic<int> calls{0};
    auto cache = open(1024, [&](const fs::path&) {
        if (++calls == 3) { // opening and indexing measure the drive too
            entered.set_value();
            released.wait();
        }
        return std::uint64_t{1} << 40;
    });
    cache->write(7, 0, bytes("abcd"), tag, false);
    cache->write(7, 1, bytes("efgh"), tag, false);
    entered.get_future().wait();
    auto closing = std::async(std::launch::async, [&] { cache.reset(); });
    EXPECT_EQ(closing.wait_for(std::chrono::milliseconds(50)), std::future_status::timeout);
    release.set_value();
    closing.get();
    cache = open();
    cache->flush();
    EXPECT_TRUE(cache->contains(7, 0));
    EXPECT_FALSE(cache->contains(7, 1));
}
// Deleting a file takes about 30 ms on an SD card under Android, and a game can be thousands.
TEST_F(DiskCacheTest, DeletingAGameDoesNotHoldUpNewData) {
    auto left = [&] { // blocks waiting to be deleted
        int n = 0;
        for (auto& e : fs::recursive_directory_iterator(dir / DiskCache::folder))
            n += e.path().extension() == ".blk" && e.path().string().find("trash-") != std::string::npos;
        return n;
    };
    std::promise<void> entered, release;
    auto released = release.get_future().share();
    std::atomic<int> calls{0}, left_at_second_write{-1};
    auto cache = open(1024, [&](const fs::path&) {
        ++calls;
        if (calls == 6) { // after opening, indexing and the three blocks below
            entered.set_value();
            released.wait();
        } else if (calls == 7) {
            left_at_second_write = left();
        }
        return std::uint64_t{1} << 40;
    });
    for (std::uint64_t b = 0; b < 3; ++b)
        cache->write(7, b, bytes(b == 2 ? "ij" : "abcd"), tag, false);
    cache->flush();
    auto other = file;
    other["file_id"] = 8;
    cache->attach(other);
    cache->write(8, 0, bytes("wxyz"), tag, false);
    entered.get_future().wait();
    cache->remove(7);
    cache->write(8, 1, bytes("WXYZ"), tag, false);
    release.set_value();
    cache->flush();
    EXPECT_GE(left_at_second_write, 2);
    EXPECT_EQ(left(), 0);
    EXPECT_TRUE(cache->contains(8, 1));
    EXPECT_EQ(entries().size(), 1u);
}
TEST_F(DiskCacheTest, DeletesWhatItCannotUse) {
    auto root = dir / DiskCache::folder;
    auto unreadable = root / "f7-s10-b4-t0123456789abcdef"; // as an earlier version wrote it
    fs::create_directories(unreadable);
    fs::create_directories(root / "trash-1" / "x");
    std::ofstream(unreadable / "0.blk") << "abcd";
    std::ofstream(root / "stray") << "x";
    auto cache = open();
    cache->flush();
    EXPECT_TRUE(fs::is_empty(root));
    cache->write(7, 0, bytes("abcd"), tag, false);
    cache->flush();
    EXPECT_EQ(text(cache->read(7, 0)), "abcd");
}
TEST_F(DiskCacheTest, DoesNotServeADamagedBlock) {
    store("abcd");
    auto damaged = entries().at(0) / "0.blk";
    auto size = fs::file_size(damaged);
    for (const auto& content : {std::string(size, '\0'), "abcx" + std::string(size - 4, '\0')}) {
        std::ofstream(damaged, std::ios::binary) << content;
        auto cache = open();
        cache->flush();
        EXPECT_EQ(text(cache->read(7, 0)), "<none>");
        EXPECT_FALSE(cache->contains(7, 0));
        EXPECT_FALSE(fs::exists(damaged));
        EXPECT_EQ(cache->total_bytes(), 0u);
    }
}
TEST_F(DiskCacheTest, ABlockMovedFromAnotherVersionDoesNotMatch) {
    store("abcd");
    auto path = entries().at(0) / "0.blk";
    auto cache = open();
    cache->write(7, 0, bytes("ABCD"), "\"v2\"", false);
    cache->flush();
    fs::path copy = dir / "copy";
    fs::copy_file(path, copy);
    cache->write(7, 0, bytes("abcd"), tag, false);
    cache->flush();
    fs::copy_file(copy, path, fs::copy_options::overwrite_existing);
    EXPECT_EQ(text(cache->read(7, 0)), "<none>");
}
TEST_F(DiskCacheTest, KeepsServersAndFilesWithTheSameNumberApart) {
    file["full_path"] = "roms/gc/a.iso";
    file["md5_hash"] = "aaaa";
    auto use = [&](const DiskCache::Json& f, const std::string& server) {
        DiskCache cache(dir, 1024, 4);
        cache.attach(f, server);
        cache.flush();
        auto found = text(cache.read(7, 0));
        cache.write(7, 0, bytes("abcd"), tag, false);
        cache.flush();
        return found;
    };
    auto renamed = file, replaced = file;
    renamed["full_path"] = "roms/gc/b.iso";
    replaced["md5_hash"] = "bbbb";
    EXPECT_EQ(use(file, "https://a"), "<none>");
    EXPECT_EQ(use(file, "https://a"), "abcd");
    EXPECT_EQ(use(file, "https://b"), "<none>");
    EXPECT_EQ(use(renamed, "https://b"), "<none>");
    EXPECT_EQ(use(file, "https://b"), "<none>");
    EXPECT_EQ(use(replaced, "https://b"), "<none>");
}
TEST_F(DiskCacheTest, CapacityFollowsTheFreeSpace) {
    constexpr auto reserve = std::uint64_t{1} << 30;
    std::atomic<std::uint64_t> free{reserve + 12};
    auto cache = open(1024, [&](const fs::path&) { return free.load(); });
    EXPECT_EQ(cache->capacity(), 12u);
    cache->write(7, 0, bytes("abcd"), tag, false);
    cache->flush();
    free = reserve - 3;
    cache->write(7, 1, bytes("efgh"), tag, false);
    cache->flush();
    EXPECT_LE(cache->capacity(), 1u);
    free = ~std::uint64_t{0};
    cache->write(7, 1, bytes("efgh"), tag, false);
    cache->flush();
    EXPECT_EQ(cache->capacity(), 1024u);
}
TEST_F(DiskCacheTest, MakesRoomOnAFullDriveWithItsOldestBlocks) {
    constexpr auto reserve = std::uint64_t{1} << 30;
    std::atomic<std::uint64_t> free{~std::uint64_t{0}};
    auto cache = open(1024, [&](const fs::path&) { return free.load(); });
    cache->write(7, 0, bytes("abcd"), tag, false);
    cache->write(7, 1, bytes("efgh"), tag, false);
    cache->flush();
    free = reserve;
    cache->write(7, 2, bytes("ij"), tag, false);
    cache->flush();
    EXPECT_FALSE(cache->contains(7, 0));
    EXPECT_TRUE(cache->contains(7, 1));
    EXPECT_TRUE(cache->contains(7, 2));
    free = reserve - 100; // more than the cache could give back
    cache->write(7, 0, bytes("abcd"), tag, false);
    cache->flush();
    EXPECT_TRUE(cache->contains(7, 1));
    EXPECT_FALSE(cache->contains(7, 0));
}
#ifndef _WIN32
TEST_F(DiskCacheTest, HoldsNothingMoreWhileTheDriveRefusesWrites) {
    if (::geteuid() == 0)
        GTEST_SKIP() << "root may write anywhere";
    auto cache = open();
    cache->flush();
    auto root = dir / DiskCache::folder;
    fs::permissions(root, fs::perms::owner_read | fs::perms::owner_exec);
    cache->write(7, 0, bytes("abcd"), tag, false);
    cache->flush();
    EXPECT_EQ(cache->capacity(), 0u);
    EXPECT_FALSE(cache->contains(7, 0));
    fs::permissions(root, fs::perms::owner_all);
    cache->write(7, 0, bytes("abcd"), tag, false);
    cache->flush();
    EXPECT_EQ(cache->capacity(), 1024u);
    EXPECT_TRUE(cache->contains(7, 0));
}
TEST_F(DiskCacheTest, SurvivesAFolderItCannotRead) {
    if (::geteuid() == 0)
        GTEST_SKIP() << "root may read anything";
    store("abcd");
    auto locked = entries().at(0);
    fs::permissions(locked, fs::perms::none);
    auto cache = open();
    cache->flush();
    EXPECT_FALSE(cache->read(7, 0).has_value());
    EXPECT_FALSE(cache->clear());
    std::error_code ignored;
    for (auto& e : entries())
        fs::permissions(e, fs::perms::owner_all, ignored);
    if (fs::exists(locked))
        fs::permissions(locked, fs::perms::owner_all);
}
TEST_F(DiskCacheTest, AnErrorOnItsThreadOnlyTurnsItOff) {
    auto cache = open(1024, [opener = std::this_thread::get_id()](const fs::path&) -> std::uint64_t {
        if (std::this_thread::get_id() != opener)
            throw std::runtime_error("drive removed");
        return ~std::uint64_t{0};
    });
    cache->flush();
    EXPECT_FALSE(cache->usable());
    EXPECT_EQ(cache->capacity(), 0u);
    cache->write(7, 0, bytes("abcd"), tag, true);
    EXPECT_FALSE(cache->read(7, 0).has_value());
}
#endif
// Random use from several threads; afterwards the index matches the folder.
TEST_F(DiskCacheTest, StaysConsistentUnderConcurrentUse) {
    DiskCache cache(dir, 2000, 4);
    auto version = [](int id, int v) {
        return DiskCache::Json{{"file_id", id}, {"size_bytes", 400}, {"last_modified", std::to_string(v)}};
    };
    for (int id = 1; id <= 4; ++id)
        cache.attach(version(id, 0));
    std::atomic<int> wrong{0}, uncleared{0};
    std::vector<std::thread> threads;
    for (unsigned n = 0; n < 6; ++n)
        threads.emplace_back([&, n] {
            std::mt19937 random(n);
            for (int i = 0; i < 3000; ++i) {
                const int id = 1 + random() % 4;
                const std::uint64_t b = random() % 100;
                const auto op = random() % 1000;
                const std::string tag(1, random() % 64 ? 'a' : 'b');
                if (op < 500) {
                    cache.write(id, b, Bytes(4, tag[0]), tag, random() % 2);
                } else if (op < 980) {
                    auto block = cache.read(id, b);
                    wrong += block && block->data != Bytes(4, block->tag[0]);
                } else if (op < 985) {
                    cache.remove(id);
                } else if (op < 988) {
                    uncleared += !cache.clear();
                } else {
                    cache.attach(version(id, random() % 3));
                }
            }
        });
    for (auto& t : threads)
        t.join();
    cache.flush();
    EXPECT_EQ(wrong, 0);
    EXPECT_EQ(uncleared, 0);
    std::uint64_t stored = 0, listed = 0;
    for (auto& e : fs::recursive_directory_iterator(dir))
        stored += e.is_regular_file() && e.path().extension() == ".blk";
    for (int id = 1; id <= 4; ++id)
        for (std::uint64_t b = 0; b < 100; ++b)
            if (cache.contains(id, b)) {
                ++listed;
                EXPECT_TRUE(cache.read(id, b).has_value());
            }
    EXPECT_EQ(listed, stored);
    EXPECT_EQ(cache.total_bytes(), stored * 4);
    EXPECT_LE(cache.total_bytes(), 2000u);
    EXPECT_GT(stored, 0u);
}
