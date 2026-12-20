#include "memory.hpp"
#include "progressive.hpp"
#include "trace_file.hpp"
#include <gtest/gtest.h>
#include <atomic>
#include <functional>
#include <future>
#include <mutex>
#include <random>
#include <sstream>
#include <string>
#include <vector>
using namespace romm;
namespace {
using Json = RomMApi::Json;
struct Fixture {
    std::atomic<unsigned> requests{0};
    std::string tag = "\"v1\"";
    long status = 206;
    bool malformed = false;
    RomMApi api{"https://example.invalid", "test", "test",
                [this](const std::string&, const std::map<std::string, std::string>& h,
                       const HttpOptions&) {
                    ++requests;
                    auto range = h.at("Range");
                    auto dash = range.find('-');
                    auto start = std::stoull(range.substr(6, dash - 6)),
                         end = std::stoull(range.substr(dash + 1));
                    HttpResponse r;
                    r.status = status;
                    r.headers["etag"] = tag;
                    r.headers["content-range"] = malformed ? "invalid"
                                                           : "bytes " + std::to_string(start) +
                                                                 "-" + std::to_string(end) + "/8";
                    for (auto i = start; i <= end; ++i)
                        r.body.push_back(static_cast<unsigned char>('a' + i));
                    return r;
                }};
    RequestScheduler scheduler;
    BlockCache cache{api, scheduler, 4, 8, 1, 0};
    Json file = {{"file_id", 42},
                 {"filename", "test.bin"},
                 {"size_bytes", 8},
                 {"md5_hash", "e8dc4081b13434b45189a720b77b6818"}};
};
// A file of `size` bytes in 4-byte blocks whose server records every requested range.
struct Wide {
    explicit Wide(std::uint64_t bytes, std::size_t capacity = 1024)
        : size(bytes), cache{api, scheduler, 4, capacity, 1, 0} {}
    static unsigned char at(std::uint64_t i) {
        return static_cast<unsigned char>('a' + i % 26);
    }
    BlockCache::Bytes expected(std::uint64_t offset, std::uint64_t count) const {
        BlockCache::Bytes out;
        for (auto i = offset; i < offset + count; ++i)
            out.push_back(at(i));
        return out;
    }
    std::vector<std::string> requested() {
        std::lock_guard<std::mutex> lock(mutex);
        return ranges;
    }
    const std::uint64_t size;
    std::mutex mutex;
    std::vector<std::string> ranges;
    std::function<void()> before_response;
    RomMApi api{"https://example.invalid", "test", "test",
                [this](const std::string&, const std::map<std::string, std::string>& h,
                       const HttpOptions&) {
                    auto range = h.at("Range").substr(6);
                    {
                        std::lock_guard<std::mutex> lock(mutex);
                        ranges.push_back(range);
                    }
                    if (before_response)
                        before_response();
                    auto dash = range.find('-');
                    auto start = std::stoull(range.substr(0, dash)),
                         end = std::stoull(range.substr(dash + 1));
                    HttpResponse r;
                    r.status = 206;
                    r.headers["etag"] = "\"v1\"";
                    r.headers["content-range"] = "bytes " + range + "/" + std::to_string(size);
                    for (auto i = start; i <= end; ++i)
                        r.body.push_back(at(i));
                    return r;
                }};
    RequestScheduler scheduler;
    BlockCache cache;
    Json file = {{"file_id", 7}, {"filename", "wide.bin"}, {"size_bytes", size}};
};
} // namespace
TEST(NativeStreaming, ReadFetchesMissingBlocksInOneRequest) {
    Wide w(32);
    EXPECT_EQ(w.cache.read(w.file, 0, 32), w.expected(0, 32));
    EXPECT_EQ(w.requested(), (std::vector<std::string>{"0-31"}));
    EXPECT_EQ(w.cache.stats()["cached_blocks"], 8);
}
TEST(NativeStreaming, ReadRequestsOnlyTheBlocksItLacks) {
    Wide w(32);
    w.cache.fetch(w.file, 2);
    EXPECT_EQ(w.cache.read(w.file, 1, 30), w.expected(1, 30));
    EXPECT_EQ(w.requested(), (std::vector<std::string>{"8-11", "0-7", "12-31"}));
}
TEST(NativeStreaming, ReadSplitsRunsLongerThanTheRunSize) {
    Wide w(32);
    w.cache.max_run_bytes = 12;
    EXPECT_EQ(w.cache.read(w.file, 0, 32), w.expected(0, 32));
    EXPECT_EQ(w.requested(), (std::vector<std::string>{"0-11", "12-23", "24-31"}));
}
TEST(NativeStreaming, ReadRunsFitInTheCache) {
    Wide w(32, 8);
    EXPECT_EQ(w.cache.read(w.file, 0, 32), w.expected(0, 32));
    EXPECT_EQ(w.requested(), (std::vector<std::string>{"0-7", "8-15", "16-23", "24-31"}));
    EXPECT_LE(w.cache.stats()["cached_bytes"].get<std::size_t>(), 8u);
}
namespace {
// Sends the first `cut` bytes of a response, then waits until `release` is set, then sends the rest
// or, with `fail`, breaks off.
struct Trickle {
    explicit Trickle(std::uint64_t bytes) : size(bytes) {}
    const std::uint64_t size;
    std::atomic<std::uint64_t> cut{0};
    std::atomic_bool fail{false};
    std::promise<void> release;
    std::shared_future<void> released = release.get_future().share();
    std::atomic<unsigned> requests{0};
    RomMApi api{"https://example.invalid", "test", "test",
                [this](const std::string&, const std::map<std::string, std::string>& h,
                       const HttpOptions& options) {
                    ++requests;
                    auto range = h.at("Range").substr(6);
                    auto dash = range.find('-');
                    auto start = std::stoull(range.substr(0, dash)),
                         end = std::stoull(range.substr(dash + 1));
                    HttpResponse r;
                    r.status = 206;
                    r.headers["etag"] = "\"v1\"";
                    r.headers["content-range"] = "bytes " + range + "/" + std::to_string(size);
                    for (auto i = start; i <= end; ++i) {
                        if (cut && i == start + cut) {
                            options.received(r);
                            released.wait();
                            cut = 0;
                            if (fail.exchange(false))
                                throw HttpError("Connection lost");
                        }
                        r.body.push_back(Wide::at(i));
                    }
                    return r;
                }};
    RequestScheduler scheduler;
    BlockCache cache{api, scheduler, 4, 1024, 2, 0};
    BlockCache::Json file = {{"file_id", 7}, {"filename", "wide.bin"}, {"size_bytes", size}};
};
} // namespace
TEST(NativeStreaming, ReadsBlocksBeforeTheRestOfTheirRequestArrives) {
    Trickle t(32);
    t.cut = 10;
    auto run = std::async(std::launch::async, [&] { return t.cache.fetch_run(t.file, 0, 7, true); });
    auto read = std::async(std::launch::async, [&] {
        while (!t.requests)
            std::this_thread::yield();
        return t.cache.read(t.file, 4, 4);
    });
    auto early = read.wait_for(std::chrono::seconds(3));
    EXPECT_EQ(t.cache.stats()["cached_blocks"], 2);
    EXPECT_EQ(t.cache.stats()["pending_blocks"], 6);
    t.release.set_value();
    EXPECT_EQ(early, std::future_status::ready);
    EXPECT_EQ(read.get(), (BlockCache::Bytes{'e', 'f', 'g', 'h'}));
    EXPECT_EQ(run.get()->size(), 32u);
    EXPECT_EQ(t.requests, 1u);
    EXPECT_EQ(t.cache.stats()["downloaded_bytes"], 32);
}
TEST(NativeStreaming, KeepsTheBlocksThatArrivedBeforeAnError) {
    Trickle t(32);
    t.cut = 10;
    t.fail = true;
    t.release.set_value();
    EXPECT_EQ(t.cache.read(t.file, 0, 32).size(), 32u);
    EXPECT_EQ(t.requests, 2u); // the second one for the six blocks that were missing
    EXPECT_EQ(t.cache.stats()["downloaded_bytes"], 32);
    EXPECT_EQ(t.cache.stats()["http_errors"], 1);
    EXPECT_EQ(t.cache.stats()["pending_blocks"], 0);
}
namespace {
using namespace std::chrono_literals;
// Sends its responses block by block and asks `before` about each block first.
struct Blockwise {
    std::function<void(std::uint64_t first, std::uint64_t index)> before = [](auto, auto) {};
    RomMApi api{"https://example.invalid", "test", "test",
                [this](const std::string&, const std::map<std::string, std::string>& h,
                       const HttpOptions& options) {
                    auto range = h.at("Range").substr(6);
                    auto dash = range.find('-');
                    auto start = std::stoull(range.substr(0, dash)),
                         end = std::stoull(range.substr(dash + 1));
                    HttpResponse r;
                    r.status = 206;
                    r.headers["etag"] = "\"v1\"";
                    r.headers["content-range"] = "bytes " + range + "/400";
                    for (auto b = start / 4; b <= end / 4; ++b) {
                        before(start / 4, b - start / 4);
                        for (auto i = b * 4; i < b * 4 + 4; ++i)
                            r.body.push_back(Wide::at(i));
                        options.received(r);
                    }
                    return r;
                }};
    RequestScheduler scheduler{2, 2};
    Trace trace;
    BlockCache cache{api, scheduler, 4, 1024, 1, 0, {}, nullptr, &trace};
    BlockCache::Json file = {{"file_id", 7}, {"filename", "wide.bin"}, {"size_bytes", 400}};

    auto download(std::uint64_t first, const std::atomic_bool* cancel = nullptr) {
        return std::async(std::launch::async, [this, first, cancel] {
            return cache.fetch_run(file, first, first + 7, true, cancel)->size();
        });
    }
    auto play(std::uint64_t block, std::size_t blocks = 1) {
        return std::async(std::launch::async,
                          [this, block, blocks] { return cache.read(file, block * 4, blocks * 4).size(); });
    }
};
template <class T> bool done(std::future<T>& f, std::chrono::milliseconds within = 3s) {
    return f.wait_for(within) == std::future_status::ready;
}
// A download of blocks 0 to 7 that has begun, and a read of blocks 50 and 51 whose data arrives
// slowly.
struct GameWaits : ::testing::Test {
    Blockwise s;
    std::promise<void> asked, answer;
    std::shared_future<void> game_asked = asked.get_future().share(), answered = answer.get_future().share();
    std::atomic_bool fail{false};
    std::future<std::size_t> download, read;
    void begin(const std::atomic_bool* cancel = nullptr) {
        s.before = [this](std::uint64_t first, std::uint64_t index) {
            if (first == 0 && index == 1)
                game_asked.wait();
            if (first == 50 && index == 1) {
                asked.set_value();
                answered.wait();
                if (fail)
                    throw HttpError("Connection lost");
            }
        };
        download = s.download(0, cancel);
        read = s.play(50, 2);
    }
};
} // namespace
TEST_F(GameWaits, ADownloadMakesWayForTheGame) {
    begin();
    EXPECT_FALSE(done(download, 300ms));
    answer.set_value();
    EXPECT_EQ(read.get(), 8u);
    EXPECT_TRUE(done(download));
    EXPECT_EQ(download.get(), 32u);
    EXPECT_EQ(s.cache.read(s.file, 0, 32), Wide(400).expected(0, 32));
}
TEST_F(GameWaits, ADownloadGoesOnAfterAFailedRequestOfTheGame) {
    fail = true;
    begin();
    EXPECT_FALSE(done(download, 300ms));
    answer.set_value();
    EXPECT_THROW(read.get(), StreamError);
    EXPECT_TRUE(done(download));
}
TEST_F(GameWaits, ADownloadMakesWayOnlyForSoLong) {
    s.cache.max_hold = 50ms;
    begin();
    EXPECT_TRUE(done(download));
    answer.set_value();
    EXPECT_EQ(read.get(), 8u);
}
TEST_F(GameWaits, ADownloadThatMakesWayCanBeStopped) {
    std::atomic_bool stop{false};
    begin(&stop);
    EXPECT_FALSE(done(download, 100ms));
    stop = true;
    EXPECT_TRUE(done(download));
    EXPECT_THROW(download.get(), StreamError);
    answer.set_value();
    read.get();
    EXPECT_EQ(s.cache.stats()["pending_blocks"], 0);
}
TEST_F(GameWaits, OtherReadsOfTheGameDontMakeWay) {
    begin();
    game_asked.wait();
    auto other = s.play(70);
    EXPECT_TRUE(done(other));
    answer.set_value();
}
TEST_F(GameWaits, TheRecordingShowsHowLongADownloadMadeWay) {
    auto path = std::filesystem::temp_directory_path() / ("romm-hold-" + std::to_string(std::random_device{}()));
    s.trace.start(path, {});
    begin();
    EXPECT_FALSE(done(download, 300ms));
    answer.set_value();
    download.get();
    read.get();
    s.trace.stop();
    auto requests = TraceFile(path).of(Trace::Kind::request);
    std::filesystem::remove(path);
    ASSERT_EQ(requests.size(), 2u);
    for (auto& r : requests) {
        if (r.detail & Trace::background)
            EXPECT_GE(r.held, 250);
        else
            EXPECT_EQ(r.held, 0);
    }
}
TEST(NativeStreaming, ADownloadGoesOnUntilTheGamesDataArrives) {
    Blockwise s;
    std::promise<void> asked, answer;
    auto game_asked = asked.get_future().share(), answered = answer.get_future().share();
    s.before = [&](std::uint64_t first, std::uint64_t index) {
        if (first == 0 && index == 1)
            game_asked.wait();
        if (first == 50) {
            asked.set_value();
            answered.wait();
        }
    };
    auto download = s.download(0);
    auto read = s.play(50);
    EXPECT_TRUE(done(download));
    answer.set_value();
    EXPECT_EQ(read.get(), 4u);
}
TEST(NativeStreaming, ADownloadTheGameWaitsForGoesOn) {
    Blockwise s;
    std::promise<void> release;
    auto released = release.get_future().share();
    s.before = [&](std::uint64_t first, std::uint64_t index) {
        if (first == 0 && index == 2)
            released.wait();
        // The other download starts once the game waits for block 5.
        while (first == 20 && s.cache.stats()["pending_waits"] == 0)
            std::this_thread::yield();
    };
    auto needed = s.download(0);
    while (s.cache.stats()["pending_blocks"] == 0)
        std::this_thread::yield();
    auto other = s.download(20);
    auto read = s.play(5);
    EXPECT_FALSE(done(other, 300ms));
    release.set_value();
    EXPECT_TRUE(done(read));
    EXPECT_TRUE(done(needed));
    EXPECT_TRUE(done(other));
}
TEST(NativeStreaming, ADownloadThatMakesWayGoesOnWhenTheGameNeedsIt) {
    Blockwise s;
    std::promise<void> asked, answer;
    auto game_asked = asked.get_future().share(), answered = answer.get_future().share();
    s.before = [&](std::uint64_t first, std::uint64_t index) {
        if (first == 0 && index == 1)
            game_asked.wait();
        if (first == 50 && index == 1) {
            asked.set_value();
            answered.wait();
        }
    };
    auto download = s.download(0);
    auto read = s.play(50, 2);
    EXPECT_FALSE(done(download, 100ms));
    auto second = s.play(6);
    EXPECT_TRUE(done(second));
    EXPECT_FALSE(done(read, 0ms));
    answer.set_value();
}
TEST(NativeStreaming, HandsOutACachedBlockWithoutCopyingIt) {
    Wide w(32);
    w.cache.read(w.file, 0, 32);
    auto first = w.cache.fetch_run(w.file, 2, 2), second = w.cache.fetch_run(w.file, 2, 2);
    EXPECT_EQ(*first, w.expected(8, 4));
    EXPECT_EQ(first.get(), second.get());
}
TEST(NativeStreaming, KeepsABlockWhileItIsInUse) {
    Wide w(32, 4);
    w.cache.fetch_run(w.file, 0, 0);
    auto used = w.cache.fetch_run(w.file, 0, 0);
    w.cache.fetch_run(w.file, 1, 1);
    EXPECT_FALSE(w.cache.contains({7, 0}));
    EXPECT_EQ(*used, w.expected(0, 4));
    EXPECT_EQ(w.cache.stats()["cached_bytes"], 4);
}
TEST(NativeStreaming, ReadsGoOnWhileAFileIsVerified) {
    const std::uint64_t block = 1 << 20, size = 128 * block;
    RomMApi api("https://example.invalid", "test", "test",
                [&](const std::string&, const std::map<std::string, std::string>& h,
                    const HttpOptions&) {
                    auto range = h.at("Range").substr(6);
                    auto dash = range.find('-');
                    HttpResponse r;
                    r.status = 206;
                    r.headers["etag"] = "\"v1\"";
                    r.headers["content-range"] = "bytes " + range + "/" + std::to_string(size);
                    r.body.resize(std::stoull(range.substr(dash + 1)) - std::stoull(range) + 1);
                    return r;
                });
    RequestScheduler scheduler;
    BlockCache cache(api, scheduler, block, size, 1, 0);
    Json file = {{"file_id", 7},
                 {"filename", "zeros.bin"},
                 {"size_bytes", size},
                 {"md5_hash", "fde9e0818281836e4fc0edfede2b8762"}};
    cache.read(file, 0, size);
    using Clock = std::chrono::steady_clock;
    const auto started = Clock::now();
    auto verified = std::async(std::launch::async, [&] { return cache.verify(file); });
    Clock::duration longest{};
    while (verified.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
        const auto before = Clock::now();
        cache.read(file, 5 * block, 16);
        longest = std::max(longest, Clock::now() - before);
    }
    EXPECT_TRUE(verified.get());
    EXPECT_LT(longest, (Clock::now() - started) / 2);
}
TEST(NativeStreaming, FileStatsCountOnlyThatFilesBytes) {
    Fixture f;
    f.cache.fetch(f.file, 0);
    auto other = f.file;
    other["file_id"] = 43;
    f.cache.fetch(other, 1);
    auto stats = f.cache.file_stats(42);
    EXPECT_EQ(stats["cached_bytes"], 4);
    EXPECT_EQ(stats["downloaded_bytes"], 4);
    EXPECT_EQ(stats["http_requests"], 1);
    EXPECT_EQ(stats["total_cached_bytes"], 8);
    EXPECT_EQ(stats["max_cached_bytes"], 8);
    EXPECT_EQ(stats["total_downloaded_bytes"], 8);
}
TEST(NativeStreaming, FileStatsLeaveOutEvictedBlocks) {
    Fixture f;
    BlockCache small(f.api, f.scheduler, 4, 4, 1, 0);
    small.fetch(f.file, 0);
    small.fetch(f.file, 1);
    auto stats = small.file_stats(42);
    EXPECT_EQ(stats["cached_bytes"], 4);
    EXPECT_EQ(stats["downloaded_bytes"], 8);
}
TEST(NativeStreaming, FileStatsOfAnUnreadFileAreZero) {
    Fixture f;
    auto stats = f.cache.file_stats(99);
    EXPECT_EQ(stats["cached_bytes"], 0);
    EXPECT_EQ(stats["http_requests"], 0);
}
TEST(NativeStreaming, CrossBlockReadAndEOF) {
    Fixture f;
    EXPECT_EQ(f.cache.read(f.file, 2, 5), (BlockCache::Bytes{'c', 'd', 'e', 'f', 'g'}));
    EXPECT_EQ(f.cache.read(f.file, 7, 8), (BlockCache::Bytes{'h'}));
    EXPECT_TRUE(f.cache.read(f.file, 8, 1).empty());
    EXPECT_EQ(f.requests.load(), 1u);
    EXPECT_TRUE(f.cache.verify(f.file));
}
TEST(NativeStreaming, CacheHit) {
    Fixture f;
    f.cache.fetch(f.file, 0);
    f.cache.fetch(f.file, 0);
    EXPECT_EQ(f.requests.load(), 1u);
    EXPECT_EQ(f.cache.stats()["cache_hits"], 1);
}
TEST(NativeStreaming, ConcurrentDeduplication) {
    Fixture f;
    auto a = std::async(std::launch::async, [&] { return f.cache.fetch(f.file, 0); });
    auto b = std::async(std::launch::async, [&] { return f.cache.fetch(f.file, 0, true); });
    EXPECT_EQ(a.get(), b.get());
    EXPECT_EQ(f.requests.load(), 1u);
}
TEST(NativeStreaming, RejectsMalformedRange) {
    Fixture f;
    f.malformed = true;
    EXPECT_THROW(f.cache.fetch(f.file, 0), StreamError);
    EXPECT_EQ(f.cache.stats()["pending_blocks"], 0);
    EXPECT_EQ(f.cache.stats()["cached_blocks"], 0);
}
TEST(NativeStreaming, ChangedETagInvalidatesFile) {
    Fixture f;
    f.cache.fetch(f.file, 0);
    f.tag = "\"v2\"";
    EXPECT_THROW(f.cache.fetch(f.file, 1), StreamError);
    EXPECT_THROW(f.cache.fetch(f.file, 0), StreamError);
    EXPECT_EQ(f.cache.stats()["cached_blocks"], 0);
}
TEST(NativeStreaming, IntegrityMismatchInvalidatesFile) {
    Fixture f;
    f.cache.read(f.file, 0, 8);
    f.file["md5_hash"] = "wrong";
    EXPECT_THROW(f.cache.verify(f.file), StreamError);
    EXPECT_EQ(f.cache.stats()["cached_blocks"], 0);
}
// RomM gives an archive the hash of the game in it.
TEST(NativeStreaming, HashOfAnArchivesContentIsNoMismatch) {
    const std::string tar = std::string(257, 'x') + "ustar";
    for (const std::string& start :
         {std::string("PK\x03\x04"), std::string("7z\xBC\xAF\x27\x1C"), std::string("\x1F\x8B"),
          std::string("BZh"), std::string("\xFD" "7zXZ\0", 6), tar}) {
        const std::string data = start + std::string(20, 'x');
        RomMApi api("https://example.invalid", "test", "test",
                    [&](const std::string&, const std::map<std::string, std::string>& headers,
                        const HttpOptions&) {
                        const auto range = headers.at("Range").substr(6);
                        const auto dash = range.find('-');
                        const auto first = std::stoull(range.substr(0, dash)),
                                   last = std::stoull(range.substr(dash + 1));
                        HttpResponse r;
                        r.status = 206;
                        r.headers["etag"] = "\"v1\"";
                        r.headers["content-range"] =
                            "bytes " + range + "/" + std::to_string(data.size());
                        r.body.assign(data.begin() + first, data.begin() + last + 1);
                        return r;
                    });
        RequestScheduler scheduler;
        BlockCache cache{api, scheduler, 4, 1024, 1, 0};
        const Json file = {{"file_id", 3},
                           {"filename", "game.bin"},
                           {"size_bytes", data.size()},
                           {"md5_hash", "00000000000000000000000000000000"}};
        cache.read(file, 0, data.size());
        EXPECT_FALSE(cache.verify(file)) << start;
        EXPECT_GT(cache.stats()["cached_blocks"], 0) << start;
    }
}
TEST(NativeStreaming, EvictsLeastRecentlyUsed) {
    Fixture f;
    BlockCache small(f.api, f.scheduler, 4, 4, 1, 0);
    small.fetch(f.file, 0);
    small.fetch(f.file, 1);
    EXPECT_FALSE(small.contains({42, 0}));
    EXPECT_TRUE(small.contains({42, 1}));
    EXPECT_EQ(small.stats()["evictions"], 1);
}
namespace {
// A device with `free` bytes for the cache and everything else.
struct Device {
    explicit Device(BlockCache& cache, std::uint64_t bytes) : free(bytes), cache_(cache) {}
    std::uint64_t cached() {
        return cache_.stats()["cached_bytes"].get<std::uint64_t>();
    }
    void leave(std::size_t reserve) {
        cache_.minimum_size = 8;
        cache_.keep_free(reserve, [this] { return free - std::min(free.load(), cached()); },
                         std::chrono::milliseconds(1));
    }
    std::atomic<std::uint64_t> free;

  private:
    BlockCache& cache_;
};
template <class F> bool soon(F f) {
    for (int i = 0; i < 2000; ++i) {
        if (f())
            return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
}
} // namespace
TEST(NativeStreaming, GivesMemoryBackWhenOtherAppsNeedIt) {
    Wide f(400);
    Device device(f.cache, 1000);
    device.leave(100);
    f.cache.read(f.file, 0, 400);
    EXPECT_EQ(device.cached(), 400u);
    device.free = 300;
    EXPECT_TRUE(soon([&] { return device.cached() <= 200; }));
    EXPECT_EQ(device.cached(), 200u);
    EXPECT_TRUE(f.cache.contains({7, 99}));
    EXPECT_FALSE(f.cache.contains({7, 0}));
    device.free = 1000;
    EXPECT_TRUE(soon([&] {
        f.cache.read(f.file, 0, 400);
        return device.cached() == 400;
    }));
}
TEST(NativeStreaming, StopsGrowingBeforeMemoryRunsOut) {
    Wide f(4000, 4000);
    Device device(f.cache, 300);
    device.leave(100);
    f.cache.read(f.file, 0, 40);
    ASSERT_TRUE(soon([&] { return f.cache.limit() == 200; }));
    f.cache.read(f.file, 40, 800);
    EXPECT_LE(device.cached(), 200u);
    EXPECT_EQ(f.cache.file_stats(7)["max_cached_bytes"], 200);
    EXPECT_EQ(f.cache.capacity(), 200u);
}
TEST(NativeStreaming, KeepsALittleWhenMemoryIsShort) {
    Wide f(400);
    Device device(f.cache, 50);
    device.leave(100);
    f.cache.read(f.file, 0, 400);
    EXPECT_TRUE(soon([&] { return f.cache.limit() == 8; }));
    EXPECT_EQ(f.cache.read(f.file, 0, 40), f.expected(0, 40));
    EXPECT_LE(device.cached(), 8u);
}
TEST(NativeStreaming, UsesTheWholeCacheWhereMemoryCannotBeMeasured) {
    Wide f(400);
    std::atomic<unsigned> asked{0};
    f.cache.keep_free(1000, [&]() -> std::optional<std::uint64_t> {
        ++asked;
        return std::nullopt;
    }, std::chrono::milliseconds(1));
    f.cache.read(f.file, 0, 400);
    ASSERT_TRUE(soon([&] { return asked != 0; }));
    f.cache.read(f.file, 0, 400);
    EXPECT_EQ(f.cache.limit(), 1024u);
    EXPECT_EQ(f.cache.stats()["evictions"], 0);
}
TEST(Memory, ReadsWhatTheKernelCallsAvailable) {
    std::istringstream meminfo("MemTotal:       15621188 kB\nMemFree:         1390556 kB\n"
                               "MemAvailable:    6316816 kB\nBuffers:          227112 kB\n");
    EXPECT_EQ(available_memory(meminfo), 6316816ULL * 1024);
    std::istringstream old("MemTotal:       15621188 kB\nMemFree:         1390556 kB\n");
    EXPECT_EQ(available_memory(old), std::nullopt);
}
TEST(NativeProgressive, ReadsAheadLessWhenTheCacheHasShrunk) {
    Wide f(4000, 1000); // 250 blocks, so that 25% of them are 62
    Device device(f.cache, 180);
    device.leave(100); // 80 bytes, 20 blocks
    f.cache.read(f.file, 0, 4);
    ASSERT_TRUE(soon([&] { return f.cache.limit() == 80; }));
    ProgressiveDownloader d(f.cache, 8, 1, true, 64, .25);
    d.start(f.file, 0);
    ASSERT_TRUE(soon([&] { return d.idle(); }));
    EXPECT_TRUE(f.cache.contains({7, 5}));
    EXPECT_FALSE(f.cache.contains({7, 6}));
}
namespace {
// A game of 100 blocks and the downloader that starts it.
struct Launch {
    explicit Launch(std::size_t ram = 1024, std::size_t run = 4) : game(400, ram) {
        game.cache.max_run_bytes = run;
        downloader = std::make_unique<ProgressiveDownloader>(game.cache, 1, 1);
    }
    void replay(const std::vector<std::uint64_t>& blocks) {
        LaunchOrder::Blocks order;
        for (auto b : blocks)
            order.push_back({7, b});
        downloader->opened(game.file);
        downloader->replay(std::move(order));
    }
    bool settled() {
        return soon([&] { return downloader->idle(); });
    }
    // The blocks in the order in which they were requested.
    std::vector<std::uint64_t> requested() {
        std::vector<std::uint64_t> out;
        for (const auto& r : game.requested())
            out.push_back(std::stoull(r) / 4);
        return out;
    }
    Wide game;
    std::unique_ptr<ProgressiveDownloader> downloader;
};
} // namespace
TEST(NativeLaunch, DownloadsTheLastLaunchBeforeAnythingElse) {
    Launch l;
    l.replay({50, 51, 20, 7});
    l.downloader->start(l.game.file, 0);
    ASSERT_TRUE(l.settled());
    auto order = l.requested();
    ASSERT_EQ(order.size(), 100u);
    order.resize(5);
    EXPECT_EQ(order, (std::vector<std::uint64_t>{50, 51, 20, 7, 0}));
}
TEST(NativeLaunch, DownloadsNeighboursInOneRequest) {
    Launch l(1024, 16);
    l.replay({50, 51, 52, 20, 21, 7});
    ASSERT_TRUE(l.settled());
    EXPECT_EQ(l.game.requested(), (std::vector<std::string>{"200-211", "80-87", "28-31"}));
}
TEST(NativeLaunch, StaysWithinAThirdOfTheCacheAheadOfTheGame) {
    Launch l(60); // 15 blocks
    std::vector<std::uint64_t> blocks;
    for (std::uint64_t b = 0; b < 20; ++b)
        blocks.push_back(99 - 2 * b);
    l.replay(blocks);
    ASSERT_TRUE(l.settled());
    EXPECT_EQ(l.requested().size(), 5u);
    EXPECT_TRUE(l.downloader->expected(7, 99, 99));
    EXPECT_TRUE(l.downloader->expected(7, 99, 99)); // counts once
    EXPECT_TRUE(l.downloader->expected(7, 97, 97));
    ASSERT_TRUE(l.settled());
    EXPECT_EQ(l.requested(), (std::vector<std::uint64_t>{99, 97, 95, 93, 91, 89, 87}));
}
TEST(NativeLaunch, GoesOnWhereItWasWhenTheListGrows) {
    Launch l(60); // 5 blocks ahead of the game
    l.replay({10, 11, 12});
    ASSERT_TRUE(l.settled());
    for (std::uint64_t b : {10, 11, 40})
        l.downloader->expected(7, b, b);
    // Three of these have been read by now.
    l.replay({10, 40, 11, 12, 20, 22, 24, 26, 28, 30, 32});
    ASSERT_TRUE(l.settled());
    EXPECT_EQ(l.requested(), (std::vector<std::uint64_t>{10, 11, 12, 20, 22, 24, 26}));
}
TEST(NativeLaunch, WaitsForAFileToOpen) {
    Launch l;
    l.downloader->replay({{7, 5}, {7, 6}});
    ASSERT_TRUE(l.settled());
    EXPECT_TRUE(l.requested().empty());
    l.downloader->opened(l.game.file);
    ASSERT_TRUE(l.settled());
    EXPECT_EQ(l.requested(), (std::vector<std::uint64_t>{5, 6}));
}
TEST(NativeLaunch, StopsWhenTheFileCloses) {
    Launch l(60);
    l.replay({10, 20, 30, 40, 50, 60, 70});
    ASSERT_TRUE(l.settled());
    l.downloader->stop(7);
    EXPECT_TRUE(l.downloader->expected(7, 10, 10));
    ASSERT_TRUE(l.settled());
    EXPECT_EQ(l.requested().size(), 5u);
}
TEST(NativeLaunch, TellsWhichReadsTheListCovers) {
    Launch l;
    EXPECT_FALSE(l.downloader->expected(7, 5, 5));
    l.replay({5, 6, 8});
    EXPECT_TRUE(l.downloader->expected(7, 5, 6));
    EXPECT_FALSE(l.downloader->expected(7, 6, 7));
    EXPECT_FALSE(l.downloader->expected(8, 5, 5));
}
TEST(NativeLaunch, DropsTheListWhenTheGameGoesElsewhere) {
    Launch l(40);
    std::vector<std::uint64_t> blocks;
    for (std::uint64_t b = 0; b < 20; ++b)
        blocks.push_back(b);
    l.replay(blocks);
    ASSERT_TRUE(l.settled());
    for (std::uint64_t b = 50; b < 82; ++b)
        l.downloader->expected(7, b, b);
    EXPECT_TRUE(l.downloader->expected(7, 0, 0));
    EXPECT_FALSE(l.downloader->expected(7, 82, 82));
    EXPECT_FALSE(l.downloader->expected(7, 1, 1));
}
TEST(NativeLaunch, GoesOnAfterAnOutage) {
    Launch l;
    std::atomic_bool away{true};
    l.game.before_response = [&] {
        if (away)
            throw HttpError("No network");
    };
    l.replay({50, 20, 7});
    ASSERT_TRUE(soon([&] { return l.requested().size() == 1; }));
    ASSERT_TRUE(l.settled());
    EXPECT_EQ(l.requested().size(), 1u);
    away = false;
    l.downloader->expected(7, 99, 99); // a read has worked again
    ASSERT_TRUE(l.settled());
    EXPECT_EQ(l.requested(), (std::vector<std::uint64_t>{50, 50, 20, 7}));
}
TEST(NativeLaunch, DoesNothingWithoutReadAhead) {
    Wide game(400);
    ProgressiveDownloader d(game.cache, 1, 1, false);
    d.opened(game.file);
    d.replay({{7, 5}});
    EXPECT_TRUE(d.idle());
    EXPECT_FALSE(d.expected(7, 5, 5));
}
TEST(NativeStreaming, PriorityAndFileCounters) {
    Fixture f;
    f.cache.fetch(f.file, 0, true);
    f.cache.fetch(f.file, 0);
    EXPECT_EQ(f.cache.priority_stats()["background"]["http_requests"], 1);
    EXPECT_EQ(f.cache.priority_stats()["foreground"]["cache_hits"], 1);
    EXPECT_EQ(f.cache.per_file_stats()["42"]["downloaded_bytes"], 4);
    EXPECT_EQ(f.cache.per_file_stats()["42"]["cache_misses"], 1);
}
TEST(NativeStreaming, ShutdownRejectsRequests) {
    Fixture f;
    f.scheduler.shutdown();
    EXPECT_THROW(f.cache.fetch(f.file, 0), StreamError);
    EXPECT_EQ(f.requests.load(), 0u);
}

namespace {
bool wait_idle(ProgressiveDownloader& d) {
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (!d.idle() && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    return d.idle();
}
} // namespace
TEST(NativeProgressive, DownloadsCompleteFile) {
    Fixture f;
    ProgressiveDownloader d(f.cache, 1, 2);
    d.start(f.file);
    ASSERT_TRUE(wait_idle(d));
    EXPECT_EQ(f.requests.load(), 1u);
    EXPECT_TRUE(f.cache.verify(f.file));
    EXPECT_EQ(f.cache.priority_stats()["background"]["downloaded_bytes"], 8);
}
TEST(NativeProgressive, RollingWindowRespectsCapacity) {
    Fixture f;
    BlockCache small(f.api, f.scheduler, 2, 4, 1, 0);
    ProgressiveDownloader d(small, 1, 2, true, 1, .5);
    d.start(f.file, 0);
    ASSERT_TRUE(wait_idle(d));
    EXPECT_TRUE(small.contains({42, 1}));
    d.notify_read(f.file, 2, 2);
    ASSERT_TRUE(wait_idle(d));
    EXPECT_TRUE(small.contains({42, 2}));
    EXPECT_LE(small.stats()["cached_bytes"].get<size_t>(), 4u);
    EXPECT_EQ(f.requests.load(), 2u);
}
TEST(NativeProgressive, DisabledReadAhead) {
    Fixture f;
    BlockCache small(f.api, f.scheduler, 2, 4, 1, 0);
    ProgressiveDownloader d(small, 1, 2, false);
    d.start(f.file, 0);
    EXPECT_TRUE(d.idle());
    EXPECT_EQ(f.requests.load(), 0u);
}
TEST(NativeProgressive, DownloadsRunsOfBlocks) {
    Wide w(32);
    w.cache.max_run_bytes = 16;
    ProgressiveDownloader d(w.cache, 1, 1);
    d.start(w.file);
    ASSERT_TRUE(wait_idle(d));
    // The first and last blocks come first, then the rest in runs of up to 16 bytes.
    EXPECT_EQ(w.requested(), (std::vector<std::string>{"0-3", "28-31", "4-19", "20-27"}));
    EXPECT_EQ(w.cache.read(w.file, 0, 32), w.expected(0, 32));
}
TEST(NativeProgressive, ContinuesWhereTheGameReads) {
    Wide w(64);
    w.cache.max_run_bytes = 4;
    std::promise<void> entered, release;
    auto released = release.get_future().share();
    std::atomic<bool> first{true};
    w.before_response = [&] {
        if (first.exchange(false)) {
            entered.set_value();
            released.wait();
        }
    };
    ProgressiveDownloader d(w.cache, 1, 1);
    d.start(w.file);
    entered.get_future().wait();
    d.notify_read(w.file, 36, 4); // the game read block 9
    release.set_value();
    ASSERT_TRUE(wait_idle(d));
    EXPECT_EQ(w.requested(),
              (std::vector<std::string>{"0-3", "40-43", "44-47", "48-51", "52-55", "56-59",
                                        "60-63", "4-7", "8-11", "12-15", "16-19", "20-23",
                                        "24-27", "28-31", "32-35", "36-39"}));
}
TEST(NativeProgressive, KeepsItsOrderWhileTheGameReadsDownloadedData) {
    Wide w(64);
    w.cache.max_run_bytes = 4;
    w.cache.fetch(w.file, 9);
    std::promise<void> entered, release;
    auto released = release.get_future().share();
    std::atomic<bool> first{true};
    w.before_response = [&] {
        if (first.exchange(false)) {
            entered.set_value();
            released.wait();
        }
    };
    ProgressiveDownloader d(w.cache, 1, 1);
    d.start(w.file);
    entered.get_future().wait();
    d.notify_read(w.file, 32, 4); // block 8, and block 9 after it is already downloaded
    release.set_value();
    ASSERT_TRUE(wait_idle(d));
    EXPECT_EQ(w.requested()[2], "60-63");
}
TEST(NativeProgressive, KeepsItsOrderWhileTheNextBlockIsOnItsWay) {
    Wide w(64);
    w.cache.max_run_bytes = 4;
    std::promise<void> entered, release;
    auto released = release.get_future().share();
    std::atomic<int> count{0};
    w.before_response = [&] {
        if (++count == 2) {
            entered.set_value();
            released.wait();
        }
    };
    ProgressiveDownloader d(w.cache, 2, 1);
    d.start(w.file);
    entered.get_future().wait(); // block 1 is on its way
    d.notify_read(w.file, 0, 4);
    release.set_value();
    ASSERT_TRUE(wait_idle(d));
    EXPECT_EQ(w.requested()[2], "56-59");
}
TEST(NativeProgressive, ResumesAfterTheNetworkReturns) {
    Wide w(32);
    w.cache.max_run_bytes = 4;
    std::atomic_bool down{true};
    w.before_response = [&] {
        if (down)
            throw HttpError("No network");
    };
    ProgressiveDownloader d(w.cache, 1, 1);
    d.start(w.file);
    ASSERT_TRUE(wait_idle(d));
    down = false;
    w.cache.read(w.file, 8, 4);
    d.notify_read(w.file, 8, 4);
    ASSERT_TRUE(wait_idle(d));
    EXPECT_EQ(w.requested()[2], "12-15"); // after the failed request and the read
    EXPECT_EQ(w.cache.stats()["cached_blocks"], 8);
    auto requests = w.requested().size();
    d.notify_read(w.file, 8, 4);
    d.notify_read(w.file, 28, 4);
    EXPECT_TRUE(d.idle());
    EXPECT_EQ(w.requested().size(), requests);
}
TEST(NativeProgressive, ReportsWhetherAFileIsDownloading) {
    Wide w(64);
    w.cache.max_run_bytes = 4;
    std::promise<void> entered, release;
    auto released = release.get_future().share();
    std::atomic<bool> first{true};
    w.before_response = [&] {
        if (first.exchange(false)) {
            entered.set_value();
            released.wait();
        }
    };
    ProgressiveDownloader d(w.cache, 1, 1);
    EXPECT_FALSE(d.downloading(7));
    d.start(w.file);
    entered.get_future().wait();
    EXPECT_TRUE(d.downloading(7));
    EXPECT_FALSE(d.downloading(8));
    release.set_value();
    ASSERT_TRUE(wait_idle(d));
    EXPECT_FALSE(d.downloading(7));
}
TEST(NativeProgressive, ShutdownPreventsNewJobs) {
    Fixture f;
    ProgressiveDownloader d(f.cache);
    d.shutdown();
    d.start(f.file);
    EXPECT_TRUE(d.idle());
    EXPECT_EQ(f.requests.load(), 0u);
}

TEST(NativeStreaming, CancelsActiveRequest) {
    std::promise<void> entered;
    auto ready = entered.get_future();
    RomMApi api("https://example.invalid", "test", "test",
                [&](const std::string&, const std::map<std::string, std::string>&,
                    const HttpOptions& options) -> HttpResponse {
                    entered.set_value();
                    const auto deadline = std::chrono::steady_clock::now() +
                                          std::chrono::seconds(3);
                    while (std::chrono::steady_clock::now() < deadline) {
                        if (options.cancelled && options.cancelled())
                            throw HttpCancelled("Cancelled");
                        std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    }
                    throw HttpError("Cancellation timeout");
                });
    RequestScheduler scheduler;
    BlockCache cache(api, scheduler, 4, 8, 1, 0);
    const Json file = {{"file_id", 42}, {"filename", "test.bin"}, {"size_bytes", 8}};
    auto result = std::async(std::launch::async, [&] {
        try {
            cache.fetch(file, 0);
            return false;
        } catch (const StreamError& error) {
            return error.code == StreamCode::cancelled;
        }
    });
    const auto started = ready.wait_for(std::chrono::seconds(3));
    scheduler.shutdown();
    EXPECT_EQ(started, std::future_status::ready);
    EXPECT_TRUE(result.get());
    EXPECT_EQ(cache.stats()["pending_blocks"], 0);
    EXPECT_EQ(cache.stats()["cached_blocks"], 0);
}
#include "disk_cache.hpp"
#include <filesystem>
#include <fstream>
#include <random>
#ifndef _WIN32
#include <sys/stat.h>
#endif
namespace {
namespace fs = std::filesystem;
struct TempDir {
    TempDir() {
        std::random_device random;
        path = fs::temp_directory_path() /
               ("romm-stored-" + std::to_string(random()) + "-" + std::to_string(random()));
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
    fs::path path;
};
// Wide's server with a storage cache under the block cache.
struct Stored {
    explicit Stored(std::uint64_t bytes = 32, std::size_t ram = 1024, std::uint64_t stored = 1024)
        : size(bytes), disk(dir.path, stored, 4),
          cache{api, scheduler, 4, ram, 1, 0, {}, &disk} {
        cache.attach(file);
    }
    BlockCache::Bytes expected(std::uint64_t offset, std::uint64_t count) const {
        BlockCache::Bytes out;
        for (auto i = offset; i < offset + count; ++i)
            out.push_back(Wide::at(i));
        return out;
    }
    std::vector<std::string> requested() {
        std::lock_guard<std::mutex> lock(mutex);
        return ranges;
    }
    // Puts every block in storage.
    void store() {
        for (std::uint64_t b = 0; b * 4 < size; ++b)
            disk.write(7, b, expected(b * 4, 4), tag, true);
        disk.flush();
    }
    // The block cache of the next run of the app.
    std::unique_ptr<BlockCache> fresh(std::size_t ram = 1024) {
        return std::make_unique<BlockCache>(api, scheduler, 4, ram, 1, 0, HttpOptions{}, &disk);
    }
    TempDir dir;
    const std::uint64_t size;
    std::string tag = "\"v1\"";
    std::mutex mutex;
    std::vector<std::string> ranges;
    RomMApi api{"https://example.invalid", "test", "test",
                [this](const std::string&, const std::map<std::string, std::string>& h,
                       const HttpOptions&) {
                    auto range = h.at("Range").substr(6);
                    {
                        std::lock_guard<std::mutex> lock(mutex);
                        ranges.push_back(range);
                    }
                    auto dash = range.find('-');
                    auto start = std::stoull(range.substr(0, dash)),
                         end = std::stoull(range.substr(dash + 1));
                    HttpResponse r;
                    auto wanted = h.find("If-Match");
                    if (wanted != h.end() && wanted->second != tag) {
                        r.status = 412;
                        return r;
                    }
                    r.status = 206;
                    r.headers["etag"] = tag;
                    r.headers["content-range"] = "bytes " + range + "/" + std::to_string(size);
                    for (auto i = start; i <= end; ++i)
                        r.body.push_back(Wide::at(i));
                    return r;
                }};
    RequestScheduler scheduler;
    DiskCache disk;
    BlockCache cache;
    Json file = {{"file_id", 7},
                 {"filename", "wide.bin"},
                 {"size_bytes", size},
                 {"updated_at", "2026-01-01T00:00:00"}};
};
} // namespace
TEST(StoredStreaming, WritesDownloadedBlocksToStorage) {
    Stored s;
    EXPECT_EQ(s.cache.read(s.file, 0, 32), s.expected(0, 32));
    s.disk.flush();
    for (std::uint64_t b = 0; b < 8; ++b)
        EXPECT_TRUE(s.disk.contains(7, b)) << b;
}
TEST(StoredStreaming, ReadsFromStorageBeforeTheNetwork) {
    Stored s;
    s.cache.read(s.file, 0, 32);
    s.disk.flush();
    auto before = s.requested().size();
    auto other = s.fresh();
    EXPECT_EQ(other->read(s.file, 0, 32), s.expected(0, 32));
    EXPECT_EQ(s.requested().size(), before);
    EXPECT_EQ(other->stats()["disk_hits"], 8);
}
TEST(StoredStreaming, RunsSkipBlocksInStorage) {
    Stored s;
    s.disk.write(7, 2, s.expected(8, 4), s.tag, true);
    s.disk.write(7, 3, s.expected(12, 4), s.tag, true);
    s.disk.flush();
    EXPECT_EQ(s.cache.read(s.file, 0, 32), s.expected(0, 32));
    EXPECT_EQ(s.requested(), (std::vector<std::string>{"0-7", "16-31"}));
}
TEST(StoredStreaming, StoresWhatTheGameReadsFromRam) {
    Stored s(400, 1024, 16);
    s.cache.read(s.file, 0, 16);
    s.cache.used(s.file, {0, 1, 2, 3});
    s.disk.flush();
    s.cache.fetch(s.file, 10, true);
    s.disk.flush();
    EXPECT_FALSE(s.disk.contains(7, 10));
    s.cache.used(s.file, {10});
    s.disk.flush();
    EXPECT_TRUE(s.disk.contains(7, 10));
    EXPECT_EQ(s.requested().size(), 2u);
}
TEST(StoredStreaming, ReadFallsBackWhenAStoredBlockVanished) {
    Stored s;
    s.cache.read(s.file, 0, 32);
    s.disk.flush();
    fs::remove_all(s.dir.path / DiskCache::folder);
    auto before = s.requested().size();
    auto other = s.fresh();
    EXPECT_EQ(other->read(s.file, 0, 32), s.expected(0, 32));
    EXPECT_GT(s.requested().size(), before);
}
TEST(StoredStreaming, ChangedETagDropsStoredData) {
    Stored s;
    s.disk.write(7, 5, s.expected(20, 4), "\"v0\"", true);
    s.disk.flush();
    EXPECT_EQ(s.cache.read(s.file, 0, 4), s.expected(0, 4));
    s.disk.flush();
    EXPECT_FALSE(s.disk.contains(7, 5));
    ASSERT_TRUE(s.disk.contains(7, 0));
    EXPECT_EQ(s.disk.read(7, 0)->tag, s.tag);
}
// When a file is replaced on the server while part of its old version is stored, a game that has
// read old data gets an error.
TEST(StoredStreaming, NeverMixesTwoVersionsOfAFile) {
    Stored s;
    s.cache.read(s.file, 0, 8);
    s.disk.flush();
    s.tag = "\"v2\"";
    auto next = s.fresh();
    EXPECT_EQ(next->read(s.file, 0, 4), s.expected(0, 4));
    EXPECT_THROW(next->read(s.file, 8, 4), StreamError);
    EXPECT_THROW(next->read(s.file, 0, 4), StreamError);
    EXPECT_FALSE(s.disk.contains(7, 0));
    EXPECT_EQ(s.fresh()->read(s.file, 0, 32), s.expected(0, 32));
}
TEST(StoredStreaming, KeepsServersApart) {
    Stored s;
    s.cache.read(s.file, 0, 32);
    s.disk.flush();
    unsigned requests = 0;
    RomMApi other("https://other.invalid", "test", "test",
                  [&](const std::string&, const std::map<std::string, std::string>&,
                      const HttpOptions&) -> HttpResponse {
                      ++requests;
                      throw HttpError("No network");
                  });
    BlockCache cache{other, s.scheduler, 4, 1024, 1, 0, {}, &s.disk};
    cache.attach(s.file);
    EXPECT_THROW(cache.read(s.file, 0, 4), StreamError);
    EXPECT_EQ(requests, 1u);
}
TEST(StoredStreaming, IntegrityMismatchDropsStoredData) {
    Stored s;
    s.file["md5_hash"] = "00000000000000000000000000000000";
    s.cache.read(s.file, 0, 32);
    s.disk.flush();
    ASSERT_TRUE(s.disk.contains(7, 0));
    EXPECT_THROW(s.cache.verify(s.file), StreamError);
    EXPECT_FALSE(s.disk.contains(7, 0));
}
TEST(StoredStreaming, CapacityIsTheLargerCache) {
    Stored s(32, 8, 64);
    EXPECT_EQ(s.cache.capacity(), 64u);
    TempDir dir;
    auto blocker = dir.path / "file";
    std::ofstream(blocker) << "x";
    DiskCache unusable(blocker, 64, 4);
    BlockCache cache{s.api, s.scheduler, 4, 8, 1, 0, {}, &unusable};
    EXPECT_EQ(cache.capacity(), 8u);
}
TEST(StoredStreaming, FileStatsReportStorage) {
    Stored s(32, 1024, 64);
    s.cache.read(s.file, 0, 32);
    s.disk.flush();
    auto stats = s.cache.file_stats(7);
    EXPECT_EQ(stats["disk_cached_bytes"], 32);
    EXPECT_EQ(stats["total_disk_bytes"], 32);
    EXPECT_EQ(stats["max_disk_bytes"], 64);
    EXPECT_EQ(stats["disk_usable"], true);
    auto other = s.fresh();
    other->read(s.file, 0, 32);
    EXPECT_EQ(other->file_stats(7)["disk_hits"], 8);
}
TEST(StoredProgressive, DownloadsAFileThatFitsOnlyInStorage) {
    Stored s(32, 8, 64);
    ProgressiveDownloader d(s.cache, 1, 2);
    d.start(s.file);
    ASSERT_TRUE(wait_idle(d));
    s.disk.flush();
    for (std::uint64_t b = 0; b < 8; ++b)
        EXPECT_TRUE(s.disk.contains(7, b)) << b;
    EXPECT_FALSE(d.downloading(7));
}
TEST(StoredProgressive, LoadsStoredBlocksAheadOfTheReads) {
    Stored s(32, 1024, 64);
    s.store();
    ProgressiveDownloader d(s.cache, 1, 2);
    d.start(s.file);
    ASSERT_TRUE(wait_idle(d));
    EXPECT_TRUE(s.requested().empty());
    EXPECT_EQ(s.cache.stats()["cached_blocks"], 8);
    EXPECT_EQ(s.cache.read(s.file, 0, 32), s.expected(0, 32));
    EXPECT_EQ(s.cache.priority_stats()["background"]["disk_hits"], 8);
    EXPECT_EQ(s.cache.priority_stats()["foreground"]["disk_hits"], 0);
}
TEST(StoredProgressive, LoadsTheRestOfTheFileOnlyIntoFreeMemory) {
    Stored s(32, 16, 64); // room for four of the eight blocks, so it looks one block ahead
    s.store();
    ProgressiveDownloader d(s.cache, 1, 2);
    d.start(s.file);
    ASSERT_TRUE(wait_idle(d));
    EXPECT_EQ(s.cache.stats()["cached_blocks"], 4);
    EXPECT_EQ(s.cache.stats()["evictions"], 0);
}
TEST(StoredProgressive, FollowsTheReadsWhenMemoryIsFull) {
    Stored s(32, 16, 64);
    s.store();
    ProgressiveDownloader d(s.cache, 1, 2);
    d.start(s.file);
    ASSERT_TRUE(wait_idle(d));
    EXPECT_EQ(s.cache.read(s.file, 20, 4), s.expected(20, 4));
    d.notify_read(s.file, 20, 4);
    ASSERT_TRUE(wait_idle(d));
    auto before = s.cache.priority_stats()["foreground"]["disk_hits"];
    EXPECT_EQ(s.cache.read(s.file, 24, 4), s.expected(24, 4));
    EXPECT_EQ(s.cache.priority_stats()["foreground"]["disk_hits"], before);
    EXPECT_TRUE(s.requested().empty());
}
TEST(StoredProgressive, LeavesStoredBlocksAloneWithoutReadAhead) {
    Stored s(32, 1024, 64);
    s.store();
    ProgressiveDownloader d(s.cache, 1, 2, false);
    d.start(s.file);
    d.notify_read(s.file, 0, 4);
    ASSERT_TRUE(wait_idle(d));
    EXPECT_EQ(s.cache.stats()["cached_blocks"], 0);
}
TEST(StoredProgressive, StopsLoadingAClosedFile) {
    Stored s(4096, 8192, 8192);
    s.store();
    ProgressiveDownloader d(s.cache, 1, 2);
    d.start(s.file);
    d.stop(7);
    ASSERT_TRUE(wait_idle(d));
    EXPECT_LT(s.cache.stats()["cached_blocks"], 1024);
    d.start(s.file);
    ASSERT_TRUE(wait_idle(d));
    EXPECT_EQ(s.cache.stats()["cached_blocks"], 1024);
}
#ifndef _WIN32
// A stored block whose read waits until the test lets it finish: a named pipe in place of the file.
struct SlowBlock {
    SlowBlock(Stored& s, std::uint64_t block) {
        for (auto& f : fs::recursive_directory_iterator(s.dir.path))
            if (f.is_regular_file() && f.path().filename() == std::to_string(block) + ".blk")
                path = f.path();
        std::ifstream in(path, std::ios::binary);
        data.assign(std::istreambuf_iterator<char>(in), {});
        fs::remove(path);
        EXPECT_EQ(::mkfifo(path.c_str(), 0600), 0);
    }
    void finish() {
        std::ofstream(path, std::ios::binary) << data;
    }
    fs::path path;
    std::string data;
};
TEST(StoredProgressive, ReadsWaitForABlockThatIsBeingLoaded) {
    Stored s(32, 1024, 64);
    s.store();
    SlowBlock slow(s, 1);
    ProgressiveDownloader d(s.cache, 1, 2);
    d.start(s.file);
    while (s.cache.stats()["pending_blocks"] == 0)
        std::this_thread::yield();
    auto read = std::async(std::launch::async, [&] { return s.cache.read(s.file, 4, 4); });
    while (s.cache.stats()["pending_waits"] == 0)
        std::this_thread::yield();
    slow.finish();
    EXPECT_EQ(read.get(), s.expected(4, 4));
    ASSERT_TRUE(wait_idle(d));
    EXPECT_EQ(s.cache.priority_stats()["foreground"]["disk_hits"], 0);
    EXPECT_EQ(s.cache.stats()["cached_blocks"], 8);
    EXPECT_TRUE(s.requested().empty());
}
TEST(StoredProgressive, TheGamesOwnStorageReadsGoFirst) {
    Stored s(32, 1024, 64);
    s.store();
    SlowBlock slow(s, 5);
    auto read = std::async(std::launch::async, [&] { return s.cache.read(s.file, 20, 4); });
    while (s.cache.storage_reads() == 0)
        std::this_thread::yield();
    ProgressiveDownloader d(s.cache, 1, 2);
    d.start(s.file);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    EXPECT_EQ(s.cache.stats()["cached_blocks"], 0);
    slow.finish();
    EXPECT_EQ(read.get(), s.expected(20, 4));
    ASSERT_TRUE(wait_idle(d));
    EXPECT_EQ(s.cache.stats()["cached_blocks"], 8);
}
#endif
TEST(StoredProgressive, RollsWhenTheFileFitsNeitherCache) {
    Stored s(32, 16, 16);
    ProgressiveDownloader d(s.cache, 1, 2, true, 64, .25);
    d.notify_read(s.file, 0, 4);
    ASSERT_TRUE(wait_idle(d));
    EXPECT_EQ(s.requested(), (std::vector<std::string>{"4-7"}));
}
// A file larger than the RAM cache keeps downloading ahead of the game when its blocks can't be
// stored.
TEST(StoredProgressive, RollsWhileTheDriveIsFull) {
    Stored s;
    DiskCache full(s.dir.path / "full", 1024, 4, [](const fs::path&) { return 0; });
    BlockCache cache{s.api, s.scheduler, 4, 16, 1, 0, {}, &full};
    cache.attach(s.file);
    EXPECT_EQ(cache.capacity(), 16u);
    ProgressiveDownloader d(cache, 1, 2, true, 64, .25);
    cache.read(s.file, 12, 4);
    d.notify_read(s.file, 12, 4);
    ASSERT_TRUE(wait_idle(d));
    EXPECT_EQ(s.requested(), (std::vector<std::string>{"12-15", "16-19"}));
}
TEST(StoredLaunch, LoadsTheLastLaunchInItsOrder) {
    Stored s(400);
    s.store();
    auto ram = s.fresh(80); // twenty blocks
    ProgressiveDownloader d(*ram);
    LaunchOrder::Blocks order;
    for (std::uint64_t b = 0; b < 40; ++b)
        order.push_back({7, 99 - 2 * b});
    d.opened(s.file);
    d.replay(order);
    d.start(s.file, 0);
    ASSERT_TRUE(soon([&] { return d.idle(); }));
    EXPECT_TRUE(ram->loaded({7, 89}));
    // Nothing that is loaded on the side replaces a block the game is about to read.
    for (const auto& k : order) {
        ASSERT_TRUE(ram->loaded(k)) << k.second;
        ram->read(s.file, k.second * 4, 4);
        EXPECT_TRUE(d.expected(7, k.second, k.second));
        ASSERT_TRUE(soon([&] { return d.idle(); }));
    }
    EXPECT_TRUE(s.requested().empty());
}
TEST(StoredLaunch, DownloadsOnlyWhatStorageLacks) {
    Stored s(400);
    for (auto b : {50, 7})
        s.disk.write(7, b, s.expected(b * 4, 4), s.tag, true);
    s.disk.flush();
    auto ram = s.fresh();
    ram->max_run_bytes = 4;
    ProgressiveDownloader d(*ram, 1, 1);
    d.opened(s.file);
    d.replay({{7, 50}, {7, 20}, {7, 7}, {7, 30}});
    ASSERT_TRUE(soon([&] { return d.idle(); }));
    for (auto b : {50, 20, 7, 30})
        EXPECT_TRUE(ram->loaded({7, static_cast<std::uint64_t>(b)})) << b;
    EXPECT_EQ(s.requested(), (std::vector<std::string>{"80-83", "120-123"}));
}
