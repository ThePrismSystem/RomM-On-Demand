#include "progressive.hpp"
#include <gtest/gtest.h>
#include <atomic>
#include <future>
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
} // namespace
TEST(NativeStreaming, CrossBlockReadAndEOF) {
    Fixture f;
    EXPECT_EQ(f.cache.read(f.file, 2, 5), (BlockCache::Bytes{'c', 'd', 'e', 'f', 'g'}));
    EXPECT_EQ(f.cache.read(f.file, 7, 8), (BlockCache::Bytes{'h'}));
    EXPECT_TRUE(f.cache.read(f.file, 8, 1).empty());
    EXPECT_EQ(f.requests.load(), 2u);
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
    EXPECT_EQ(*a.get(), *b.get());
    EXPECT_EQ(f.requests.load(), 1u);
}
TEST(NativeStreaming, HandsOutACachedBlockWithoutCopyingIt) {
    Fixture f;
    f.cache.fetch(f.file, 0);
    auto first = f.cache.fetch(f.file, 0), second = f.cache.fetch(f.file, 0);
    EXPECT_EQ(*first, (BlockCache::Bytes{'a', 'b', 'c', 'd'}));
    EXPECT_EQ(first.get(), second.get());
}
TEST(NativeStreaming, KeepsABlockWhileItIsInUse) {
    Fixture f;
    BlockCache small(f.api, f.scheduler, 4, 4, 1, 0);
    auto used = small.fetch(f.file, 0);
    small.fetch(f.file, 1);
    EXPECT_FALSE(small.contains({42, 0}));
    EXPECT_EQ(*used, (BlockCache::Bytes{'a', 'b', 'c', 'd'}));
    EXPECT_EQ(small.stats()["cached_bytes"], 4);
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
TEST(NativeStreaming, EvictsLeastRecentlyUsed) {
    Fixture f;
    BlockCache small(f.api, f.scheduler, 4, 4, 1, 0);
    small.fetch(f.file, 0);
    small.fetch(f.file, 1);
    EXPECT_FALSE(small.contains({42, 0}));
    EXPECT_TRUE(small.contains({42, 1}));
    EXPECT_EQ(small.stats()["evictions"], 1);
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
    EXPECT_EQ(f.requests.load(), 2u);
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
