#include "disk_cache.hpp"
#include <gtest/gtest.h>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <random>
#include <string>
using namespace romm;
namespace fs = std::filesystem;
namespace {
using Bytes = DiskCache::Bytes;
Bytes bytes(const std::string& s) {
    return Bytes(s.begin(), s.end());
}
std::string text(const std::optional<Bytes>& b) {
    return b ? std::string(b->begin(), b->end()) : std::string("<none>");
}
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
    fs::path dir;
    DiskCache::Json file = {
        {"file_id", 7}, {"size_bytes", 10}, {"updated_at", "2026-01-01T00:00:00"}};
};
} // namespace
TEST_F(DiskCacheTest, StoresAndReadsABlock) {
    auto cache = open();
    cache->write(7, 0, bytes("abcd"), false);
    cache->flush();
    EXPECT_TRUE(cache->contains(7, 0));
    EXPECT_EQ(text(cache->read(7, 0)), "abcd");
    EXPECT_EQ(cache->file_bytes(7), 4u);
    EXPECT_EQ(cache->total_bytes(), 4u);
}
TEST_F(DiskCacheTest, KeepsTheShortLastBlock) {
    auto cache = open();
    cache->write(7, 2, bytes("ij"), false);
    cache->write(7, 1, bytes("efg"), false);
    cache->flush();
    EXPECT_EQ(text(cache->read(7, 2)), "ij");
    EXPECT_FALSE(cache->contains(7, 1));
}
TEST_F(DiskCacheTest, SurvivesARestart) {
    {
        auto cache = open();
        cache->set_etag(7, "\"x\"");
        cache->write(7, 0, bytes("abcd"), false);
    }
    auto cache = open();
    cache->flush();
    EXPECT_TRUE(cache->contains(7, 0));
    EXPECT_EQ(text(cache->read(7, 0)), "abcd");
    EXPECT_EQ(cache->etag(7), std::optional<std::string>("\"x\""));
}
TEST_F(DiskCacheTest, DropsDataWhenTheFileChanges) {
    auto cache = open();
    cache->write(7, 0, bytes("abcd"), false);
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
    cache->write(7, 0, bytes("abcd"), false);
    cache->write(7, 1, bytes("efgh"), false);
    cache->flush();
    EXPECT_EQ(text(cache->read(7, 0)), "abcd");
    cache->write(7, 2, bytes("ij"), false);
    cache->flush();
    EXPECT_TRUE(cache->contains(7, 0));
    EXPECT_FALSE(cache->contains(7, 1));
    EXPECT_TRUE(cache->contains(7, 2));
    EXPECT_EQ(cache->total_bytes(), 6u);
}
TEST_F(DiskCacheTest, RestartKeepsTheSizeLimit) {
    {
        auto cache = open(12);
        cache->write(7, 0, bytes("abcd"), false);
        cache->write(7, 1, bytes("efgh"), false);
        cache->write(7, 2, bytes("ij"), false);
    }
    auto cache = open(8);
    cache->flush();
    EXPECT_LE(cache->total_bytes(), 8u);
    std::uint64_t on_disk = 0;
    for (auto& e : fs::recursive_directory_iterator(dir / DiskCache::folder))
        if (e.is_regular_file() && e.path().extension() == ".blk")
            on_disk += e.file_size();
    EXPECT_LE(on_disk, 8u);
}
TEST_F(DiskCacheTest, IgnoresHalfWrittenBlocks) {
    fs::path entry;
    {
        auto cache = open();
        cache->write(7, 0, bytes("abcd"), false);
        cache->flush();
        entry = entries().at(0);
    }
    std::ofstream(entry / "1.blk.tmp") << "efgh";
    std::ofstream(entry / "2.blk") << "i";
    auto cache = open();
    cache->flush();
    EXPECT_TRUE(cache->contains(7, 0));
    EXPECT_FALSE(cache->contains(7, 1));
    EXPECT_FALSE(cache->contains(7, 2));
    EXPECT_FALSE(fs::exists(entry / "1.blk.tmp"));
    EXPECT_FALSE(fs::exists(entry / "2.blk"));
}
TEST_F(DiskCacheTest, StopsWritingWhenTheDriveIsNearlyFull) {
    auto cache = open(1024, [](const fs::path&) { return (1ULL << 30) - 1; });
    cache->write(7, 0, bytes("abcd"), false);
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
    cache.write(7, 0, bytes("abcd"), false);
    cache.flush();
    EXPECT_FALSE(cache.contains(7, 0));
    EXPECT_FALSE(cache.read(7, 0).has_value());
}
TEST_F(DiskCacheTest, DropsForegroundWritesWhenTheQueueIsFull) {
    std::promise<void> entered, release;
    auto released = release.get_future().share();
    std::atomic_bool first{true};
    auto cache = open(
        1024,
        [&](const fs::path&) {
            if (first.exchange(false)) {
                entered.set_value();
                released.wait();
            }
            return std::uint64_t{1} << 40;
        },
        4);
    cache->write(7, 0, bytes("abcd"), false);
    entered.get_future().wait();
    auto started = std::chrono::steady_clock::now();
    cache->write(7, 1, bytes("efgh"), false);
    EXPECT_LT(std::chrono::steady_clock::now() - started, std::chrono::seconds(1));
    release.set_value();
    cache->flush();
    EXPECT_TRUE(cache->contains(7, 0));
    EXPECT_FALSE(cache->contains(7, 1));
}
TEST_F(DiskCacheTest, SetEtagDropsDataWhenTheTagChanges) {
    auto cache = open();
    cache->set_etag(7, "a");
    cache->write(7, 0, bytes("abcd"), false);
    cache->flush();
    cache->set_etag(7, "a");
    EXPECT_TRUE(cache->contains(7, 0));
    cache->set_etag(7, "b");
    EXPECT_FALSE(cache->contains(7, 0));
    EXPECT_EQ(cache->etag(7), std::optional<std::string>("b"));
}
TEST_F(DiskCacheTest, RemoveDropsOneFile) {
    auto cache = open();
    auto other = file;
    other["file_id"] = 8;
    cache->attach(other);
    cache->write(7, 0, bytes("abcd"), false);
    cache->write(8, 0, bytes("wxyz"), false);
    cache->flush();
    cache->remove(7);
    EXPECT_FALSE(cache->contains(7, 0));
    EXPECT_EQ(text(cache->read(8, 0)), "wxyz");
    EXPECT_EQ(cache->total_bytes(), 4u);
}
TEST_F(DiskCacheTest, ClearDeletesOnlyItsOwnFolder) {
    std::ofstream(dir / "keep.txt") << "keep";
    auto cache = open();
    cache->write(7, 0, bytes("abcd"), false);
    cache->flush();
    cache->clear();
    EXPECT_FALSE(cache->contains(7, 0));
    EXPECT_EQ(cache->total_bytes(), 0u);
    EXPECT_TRUE(fs::exists(dir / "keep.txt"));
    cache->write(7, 0, bytes("abcd"), false);
    cache->flush();
    EXPECT_TRUE(cache->contains(7, 0));
}
TEST_F(DiskCacheTest, EraseDirectoryRemovesTheCacheFolder) {
    std::ofstream(dir / "keep.txt") << "keep";
    {
        auto cache = open();
        cache->write(7, 0, bytes("abcd"), false);
    }
    DiskCache::erase_directory(dir);
    EXPECT_FALSE(fs::exists(dir / DiskCache::folder));
    EXPECT_TRUE(fs::exists(dir / "keep.txt"));
}
TEST_F(DiskCacheTest, KeepsDataWhenOnlyTheCatalogRowWasTouched) {
    file["last_modified"] = "2025-06-01T00:00:00";
    auto cache = open();
    cache->write(7, 0, bytes("abcd"), false);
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
// Opening a cache over stored blocks doesn't wait for them to be indexed; a read does.
TEST_F(DiskCacheTest, OpensWithoutWaitingForTheIndex) {
    {
        auto cache = open();
        cache->write(7, 0, bytes("abcd"), false);
    }
    std::promise<void> opened;
    auto ready = opened.get_future().share();
    std::atomic_bool indexed_before_open{false};
    DiskCache cache(dir, 1024, 4, {}, 1ULL << 30, 64u << 20, [&] {
        if (ready.wait_for(std::chrono::seconds(2)) != std::future_status::ready)
            indexed_before_open = true;
    });
    opened.set_value();
    cache.attach(file);
    EXPECT_EQ(text(cache.read(7, 0)), "abcd");
    EXPECT_FALSE(indexed_before_open);
}
// A file attached while the index loads still loses the blocks of its older version.
TEST_F(DiskCacheTest, DropsTheOlderVersionOfAFileAttachedWhileIndexing) {
    {
        auto cache = open();
        cache->write(7, 0, bytes("abcd"), false);
    }
    auto old = entries();
    ASSERT_EQ(old.size(), 1u);
    std::promise<void> attached;
    auto ready = attached.get_future().share();
    DiskCache cache(dir, 1024, 4, {}, 1ULL << 30, 64u << 20,
                    [&] { ready.wait_for(std::chrono::seconds(2)); });
    auto changed = file;
    changed["updated_at"] = "2026-02-01T00:00:00";
    cache.attach(changed);
    attached.set_value();
    cache.flush();
    EXPECT_FALSE(cache.read(7, 0).has_value());
    EXPECT_FALSE(fs::exists(old[0]));
    EXPECT_EQ(cache.total_bytes(), 0u);
}
