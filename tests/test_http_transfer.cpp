// The HTTP client against a server on a loopback port.
#include "fake_romm.hpp"
#include "http.hpp"
#include "streaming.hpp"
#include <gtest/gtest.h>
#include <future>
#include <stdexcept>
using namespace romm;
namespace {
struct Transfer {
    FakeRomM server;
    HttpClient client{"user", "password"};
    HttpOptions options = [] {
        HttpOptions o;
        o.allow_http = true;
        return o;
    }();
    HttpResponse get() {
        return client.get("http://" + server.address() + "/api/roms/101/files/content/Game1.iso",
                          {{"Range", "bytes=0-199999"}}, options);
    }
};
} // namespace
TEST(HttpTransfer, ReportsDataAsItArrives) {
    Transfer t;
    std::size_t seen = 0;
    bool ordered = true, described = true;
    t.options.received = [&](const HttpResponse& r) {
        ordered = ordered && r.body.size() > seen;
        described = described && r.status == 206 && r.headers.count("content-range");
        seen = r.body.size();
    };
    EXPECT_EQ(t.get().body.size(), 200000u);
    EXPECT_EQ(seen, 200000u);
    EXPECT_TRUE(ordered);
    EXPECT_TRUE(described);
}
TEST(HttpTransfer, PassesOnWhatTheReceiverThrows) {
    Transfer t;
    t.options.received = [](const HttpResponse&) { throw std::out_of_range("enough"); };
    EXPECT_THROW(t.get(), std::out_of_range);
    t.options.received = {};
    EXPECT_EQ(t.get().status, 206);
}
TEST(HttpTransfer, GivesUpOnAServerThatFallsSilent) {
    Transfer t;
    t.server.hold_after = 1000;
    t.server.hold_content = true;
    t.options.stall_timeout_ms = 200;
    const auto started = std::chrono::steady_clock::now();
    EXPECT_THROW(t.get(), HttpError);
    const auto took = std::chrono::steady_clock::now() - started;
    EXPECT_GE(took, std::chrono::milliseconds(200));
    EXPECT_LT(took, std::chrono::seconds(10));
}
TEST(HttpTransfer, TimeSpentByTheReceiverIsNoSilence) {
    Transfer t;
    t.options.stall_timeout_ms = 1000;
    t.server.hold_after = 1000;
    t.server.hold_content = true;
    std::future<void> resumed;
    t.options.received = [&](const HttpResponse&) {
        if (resumed.valid())
            return;
        std::this_thread::sleep_for(std::chrono::milliseconds(1500));
        // The server needs a moment to go on.
        resumed = std::async(std::launch::async, [&] {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            t.server.hold_content = false;
        });
    };
    EXPECT_EQ(t.get().body.size(), 200000u);
}
TEST(HttpTransfer, KeepsItsConnectionUnlessAskedForANewOne) {
    Transfer t;
    t.server.keep_alive = true;
    t.get();
    t.get();
    EXPECT_EQ(t.server.connections, 1u);
    t.options.new_connection = true;
    EXPECT_EQ(t.get().status, 206);
    EXPECT_EQ(t.server.connections, 2u);
}
TEST(HttpTransfer, ReadsGoOnWhenTheirConnectionDied) {
    FakeRomM server;
    server.keep_alive = true;
    RomMApi api("http://" + server.address(), "user", "password", {}, true);
    RequestScheduler scheduler;
    BlockCache cache(api, scheduler, 65536, 4u << 20, 3, .01);
    cache.silence = std::chrono::milliseconds(300);
    const BlockCache::Json file = {
        {"file_id", 101}, {"filename", "Game1.iso"}, {"size_bytes", FakeRomM::file_size}};
    EXPECT_EQ(cache.read(file, 0, 1).at(0), FakeRomM::at(0));
    server.go_silent();
    const auto started = std::chrono::steady_clock::now();
    EXPECT_EQ(cache.read(file, 1u << 20, 1).at(0), FakeRomM::at(1u << 20));
    EXPECT_LT(std::chrono::steady_clock::now() - started, std::chrono::seconds(10));
}
TEST(HttpTransfer, PostsAndKeepsEveryCookie) {
    Transfer t;
    t.options.post = true;
    auto r = t.client.get("http://" + t.server.address() + "/api/login", {}, t.options);
    EXPECT_EQ(r.status, 200);
    EXPECT_EQ(r.headers.at("set-cookie"), "romm_csrftoken=c; path=/\nromm_session=s1; path=/");
    EXPECT_EQ(t.server.logins, 1u);
    t.options.post = false;
    EXPECT_EQ(t.get().status, 206);
}
