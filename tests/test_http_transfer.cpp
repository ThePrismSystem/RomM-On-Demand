// The HTTP client against a server on a loopback port.
#include "fake_romm.hpp"
#include "http.hpp"
#include <gtest/gtest.h>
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
