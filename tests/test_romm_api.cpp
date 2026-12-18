#include <functional>
#include <gtest/gtest.h>
#include "romm_api.hpp"
#include "content_id.hpp"

using romm::HttpError;
using romm::HttpResponse;
using romm::RomMApi;

namespace {

HttpResponse response(const std::string& body, long status = 200) {
    HttpResponse result;
    result.status = status;
    result.body.assign(body.begin(), body.end());
    return result;
}

} // namespace

TEST(RomMApi, NormalizesServer) {
    RomMApi api("https://example.invalid///", "test", "password");

    EXPECT_EQ(api.server(), "https://example.invalid");
}

TEST(RomMApi, PrefersHttps) {
    RomMApi api("http://example.invalid", "test", "password");

    EXPECT_EQ(api.server(), "https://example.invalid");
}

TEST(RomMApi, AcceptsBareHostname) {
    RomMApi api("example.invalid", "test", "password");

    EXPECT_EQ(api.server(), "https://example.invalid");
}

TEST(RomMApi, PreservesPortAndPath) {
    RomMApi api("192.168.1.100:8080/romm/", "test", "password");

    EXPECT_EQ(api.server(), "https://192.168.1.100:8080/romm");
}

TEST(RomMApi, TrimsAddressWhitespace) {
    RomMApi api("  example.invalid  ", "test", "password");

    EXPECT_EQ(api.server(), "https://example.invalid");
}

TEST(RomMApi, RejectsUnsupportedProtocol) {
    EXPECT_THROW(RomMApi("ftp://example.invalid", "test", "password"), HttpError);
}

TEST(RomMApi, RejectsEmptyAddress) {
    EXPECT_THROW(RomMApi("   ", "test", "password"), HttpError);
}

TEST(RomMApi, RejectsEmbeddedCredentials) {
    EXPECT_THROW(RomMApi("https://user:password@example.invalid", "test", "password"), HttpError);
}

TEST(RomMApi, RejectsMissingCredentials) {
    EXPECT_THROW(RomMApi("https://example.invalid", "", "password"), HttpError);
}

TEST(RomMApi, UsesFileIdentifier) {
    RomMApi api("https://example.invalid", "test", "password");

    EXPECT_EQ(api.content_url(5442, "Game (USA).chd"), "https://example.invalid/api/roms/5442/"
                                                       "files/content/Game%20%28USA%29.chd");
}

TEST(RomMApi, SupportsLargeIdentifiers) {
    RomMApi api("https://example.invalid", "test", "password");

    EXPECT_EQ(api.content_url(4294967296ULL, "game.iso"),
              "https://example.invalid/api/roms/4294967296/"
              "files/content/game.iso");
}

TEST(RomMApi, Authenticates) {
    RomMApi api("https://example.invalid", "test", "password",
                [](const auto& url, const auto&, const auto&) {
                    EXPECT_EQ(url, "https://example.invalid/api/platforms");
                    return response("[]");
                });

    EXPECT_NO_THROW(api.authenticate());
}

TEST(RomMApi, RejectsInvalidAuthentication) {
    RomMApi api("https://example.invalid", "test", "password",
                [](const auto&, const auto&, const auto&) { return response("{}", 401); });

    EXPECT_THROW(api.authenticate(), HttpError);
}

TEST(RomMApi, RejectsMalformedJson) {
    RomMApi api("https://example.invalid", "test", "password",
                [](const auto&, const auto&, const auto&) { return response("not-json"); });

    EXPECT_THROW(api.get_platforms(), HttpError);
}

TEST(RomMApi, IteratesCatalogPages) {
    unsigned requests = 0;

    RomMApi api("https://example.invalid", "test", "password",
                [&](const auto& url, const auto&, const auto&) {
                    ++requests;

                    EXPECT_NE(url.find("with_files=true"), std::string::npos);

                    if (url.find("offset=0") != std::string::npos)
                        return response(R"({"items":[{"id":1},{"id":2}],"total":3})");

                    EXPECT_NE(url.find("offset=2"), std::string::npos);

                    return response(R"({"items":[{"id":3}],"total":3})");
                });

    std::vector<int> ids;

    api.for_each_rom([&](const auto& item) { ids.push_back(item["id"].template get<int>()); }, 2);

    EXPECT_EQ(ids, (std::vector<int>{1, 2, 3}));
    EXPECT_EQ(requests, 2u);
}

TEST(RomMApi, RetriesOversizedCatalogPagesWithoutSkippingRoms) {
    std::vector<std::string> requests;
    RomMApi api("https://example.invalid", "test", "password",
                [&](const auto& url, const auto&, const auto&) {
                    const auto query = url.substr(url.find('?') + 1);
                    requests.push_back(query.substr(0, query.find("&with_files")));
                    if (requests.back() == "limit=4&offset=0")
                        return response(R"({"items":[{"id":1},{"id":2},{"id":3},{"id":4}],"total":7})");
                    if (requests.back() == "limit=4&offset=4" ||
                        requests.back() == "limit=2&offset=4")
                        throw romm::HttpResponseTooLarge("HTTP response exceeded byte limit");
                    if (requests.back() == "limit=1&offset=4")
                        return response(R"({"items":[{"id":5,"files":[{"id":101},{"id":102}]}],"total":7})");
                    if (requests.back() == "limit=1&offset=5")
                        return response(R"({"items":[{"id":6}],"total":7})");
                    EXPECT_EQ(requests.back(), "limit=1&offset=6");
                    return response(R"({"items":[{"id":7}],"total":7})");
                });

    std::vector<int> ids;
    api.for_each_rom([&](const auto& item) {
        const auto id = item["id"].template get<int>();
        ids.push_back(id);
        if (id == 5)
            EXPECT_EQ(item.at("files").size(), 2u);
    }, 4);

    EXPECT_EQ(ids, (std::vector<int>{1, 2, 3, 4, 5, 6, 7}));
    EXPECT_EQ(requests, (std::vector<std::string>{"limit=4&offset=0", "limit=4&offset=4",
                                                 "limit=2&offset=4", "limit=1&offset=4",
                                                 "limit=1&offset=5", "limit=1&offset=6"}));
}

TEST(RomMApi, StopsWhenOneRomExceedsTheResponseLimit) {
    unsigned requests = 0;
    RomMApi api("https://example.invalid", "test", "password",
                [&](const auto&, const auto&, const auto&) -> HttpResponse {
                    ++requests;
                    throw romm::HttpResponseTooLarge("HTTP response exceeded byte limit");
                });

    EXPECT_THROW(api.for_each_rom([](const auto&) { ADD_FAILURE(); }, 2),
                 romm::HttpResponseTooLarge);
    EXPECT_EQ(requests, 2u);
}

TEST(RomMApi, DoesNotRetryUnrelatedCatalogErrorsWithSmallerPages) {
    unsigned requests = 0;
    RomMApi api("https://example.invalid", "test", "password",
                [&](const auto&, const auto&, const auto&) {
                    ++requests;
                    return response("{}", 401);
                });

    EXPECT_THROW(api.for_each_rom([](const auto&) { ADD_FAILURE(); }, 100),
                 romm::AuthenticationError);
    EXPECT_EQ(requests, 1u);
}

TEST(RomMApi, FiltersCatalogPagesByPlatform) {
    RomMApi api("https://example.invalid", "test", "password",
                [](const auto& url, const auto&, const auto&) {
                    EXPECT_NE(url.find("&platform_ids=4&platform_ids=9"), std::string::npos) << url;
                    return response(R"({"items":[],"total":0})");
                });

    api.for_each_rom([](const auto&) {}, 100, {4, 9});
}

TEST(RomMApi, RequestsEveryPlatformWithoutAFilter) {
    RomMApi api("https://example.invalid", "test", "password",
                [](const auto& url, const auto&, const auto&) {
                    EXPECT_EQ(url.find("platform_ids"), std::string::npos) << url;
                    return response(R"({"items":[],"total":0})");
                });

    api.for_each_rom([](const auto&) {});
}

TEST(RomMApi, KeepsThePlatformFilterWhenItRetriesWithSmallerPages) {
    std::vector<std::string> requests;
    RomMApi api("https://example.invalid", "test", "password",
                [&](const auto& url, const auto&, const auto&) {
                    requests.push_back(url);
                    if (requests.size() == 1)
                        throw romm::HttpResponseTooLarge("HTTP response exceeded byte limit");
                    return response(R"({"items":[],"total":0})");
                });

    api.for_each_rom([](const auto&) {}, 4, {4, 9});

    ASSERT_EQ(requests.size(), 2u);
    EXPECT_NE(requests[1].find("limit=2&"), std::string::npos) << requests[1];
    EXPECT_NE(requests[1].find("&platform_ids=4&platform_ids=9"), std::string::npos) << requests[1];
}

TEST(RomMApi, RejectsIncompleteCatalog) {
    RomMApi api("https://example.invalid", "test", "password",
                [](const auto&, const auto&, const auto&) {
                    return response(R"({"items":[],"total":5})");
                });

    EXPECT_THROW(api.for_each_rom([](const auto&) {}), HttpError);
}

TEST(RomMApi, HandlesEmptyCatalog) {
    RomMApi api("https://example.invalid", "test", "password",
                [](const auto&, const auto&, const auto&) {
                    return response(R"({"items":[],"total":0})");
                });

    unsigned count = 0;

    api.for_each_rom([&](const auto&) { ++count; });

    EXPECT_EQ(count, 0u);
}

TEST(RomMApi, PreservesApprovedHTTP) {
    RomMApi api("http://example.invalid:8080/romm/", "test", "password", {}, true);

    EXPECT_EQ(api.server(), "http://example.invalid:8080/romm");

    EXPECT_EQ(api.content_url(123, "game.iso"), "http://example.invalid:8080/romm/api/roms/123/"
                                                "files/content/game.iso");
}

TEST(RomMApi, PropagatesHTTPApproval) {
    RomMApi api(
        "http://example.invalid", "test", "password",
        [](const auto& url, const auto&, const auto& options) {
            EXPECT_EQ(url, "http://example.invalid/api/platforms");

            EXPECT_TRUE(options.allow_http);

            return response("[]");
        },
        true);

    EXPECT_NO_THROW(api.authenticate());
}

TEST(RomMApi, HTTPSDoesNotEnablePlaintextTransport) {
    RomMApi api(
        "https://example.invalid", "test", "password",
        [](const auto&, const auto&, const auto& options) {
            EXPECT_FALSE(options.allow_http);

            return response("[]");
        },
        true);

    EXPECT_NO_THROW(api.authenticate());
}


TEST(RomMApi, DiscoversFirmware) {
    RomMApi api("https://example.invalid", "test", "password",
                [](const auto& url, const auto&, const auto&) {
                    EXPECT_EQ(url, "https://example.invalid/api/firmware");
                    return response(R"([{"id":42,"file_name":"bios.bin"}])");
                });

    EXPECT_EQ(api.get_firmware().size(), 1u);
    EXPECT_EQ(api.get_firmware()[0]["id"], 42);
}

TEST(RomMApi, RejectsInvalidFirmwareResponse) {
    RomMApi api("https://example.invalid", "test", "password",
                [](const auto&, const auto&, const auto&) {
                    return response("{}");
                });

    EXPECT_THROW(api.get_firmware(), romm::HttpProtocolError);
}

TEST(RomMApi, SeparatesRomAndFirmwareIdentifiers) {
    RomMApi api("https://example.invalid", "test", "password");

    const auto firmware_id = romm::firmware_file_id(42);

    EXPECT_NE(firmware_id, 42u);
    EXPECT_EQ(romm::firmware_remote_id(firmware_id), 42u);

    EXPECT_EQ(api.content_url(42, "bios.bin"),
              "https://example.invalid/api/roms/42/files/content/bios.bin");

    EXPECT_EQ(api.content_url(firmware_id, "BIOS (USA).bin"),
              "https://example.invalid/api/firmware/42/content/BIOS%20%28USA%29.bin");
}

TEST(RomMApi, UsesExistingTransportForFirmwareRanges) {
    RomMApi api("https://example.invalid", "test", "password",
                [](const auto& url, const auto& headers, const auto&) {
                    EXPECT_EQ(url, "https://example.invalid/api/firmware/42/content/bios.bin");
                    EXPECT_EQ(headers.at("Range"), "bytes=0-63");
                    return response(std::string(64, 'x'), 206);
                });

    auto result = api.content_range(
        romm::firmware_file_id(42), "bios.bin",
        {{"Range", "bytes=0-63"}}, {});

    EXPECT_EQ(result.status, 206);
    EXPECT_EQ(result.body.size(), 64u);
}


TEST(RomMApi, HandlesUnavailableFirmwareEndpoint) {
    for (long status : {403L, 404L}) {
        RomMApi api("https://example.invalid", "test", "password",
            [status](const auto&, const auto&, const auto&) {
                return response("{}", status);
            });

        EXPECT_TRUE(api.get_firmware().empty());
    }
}

TEST(RomMApi, DoesNotHideFirmwareServerErrors) {
    RomMApi api("https://example.invalid", "test", "password",
        [](const auto&, const auto&, const auto&) {
            return response("{}", 500);
        });

    EXPECT_THROW(api.get_firmware(), romm::HttpError);
}

namespace {
// A server that gives out login sessions and records what each request was sent with.
struct SessionServer {
    struct Request {
        std::string path, cookie;
        bool post;
    };
    std::vector<Request> requests;
    long login_status = 200;
    bool unreachable = false, sessions = true;
    std::function<void(const romm::HttpOptions&)> during_login = [](const auto&) {};
    int logins = 0;
    std::string live; // the session the server knows
    RomMApi api{"https://example.invalid", "test", "password",
                [this](const std::string& url, const std::map<std::string, std::string>& headers,
                       const romm::HttpOptions& options) {
                    auto cookie = headers.count("Cookie") ? headers.at("Cookie") : "";
                    auto path = url.substr(std::string("https://example.invalid").size());
                    requests.push_back({path, cookie, options.post});
                    if (path == "/api/login") {
                        during_login(options);
                        if (unreachable)
                            throw HttpError("Connection lost");
                        auto r = response("null", login_status);
                        if (login_status == 200 && sessions) {
                            live = "romm_session=s" + std::to_string(++logins);
                            r.headers["set-cookie"] = "romm_csrftoken=x; path=/\n" + live +
                                                      "; path=/; Max-Age=1209600; httponly";
                        }
                        return r;
                    }
                    auto r = response("[]");
                    if (!cookie.empty())
                        r.headers["set-cookie"] =
                            cookie == live ? live + "; path=/; Max-Age=1209600; httponly"
                                           : "romm_session=null; path=/; expires=Thu, 01 Jan 1970";
                    return r;
                }};

    // A server whose session has ended, so that the next request logs in.
    void lose_session() {
        api.log_in();
        live = "";
        api.get_platforms();
        requests.clear();
    }
    int login_attempts() const {
        int count = 0;
        for (auto& r : requests)
            count += r.path == "/api/login";
        return count;
    }
};
} // namespace

TEST(RomMApi, SendsTheLoginSessionWithLaterRequests) {
    SessionServer s;
    s.api.log_in();
    s.api.get_platforms();
    s.api.content_range(5, "game.iso", {{"Range", "bytes=0-3"}}, {});
    ASSERT_EQ(s.requests.size(), 3u);
    EXPECT_EQ(s.requests[0].path, "/api/login");
    EXPECT_TRUE(s.requests[0].post);
    EXPECT_EQ(s.requests[0].cookie, "");
    EXPECT_EQ(s.requests[1].cookie, "romm_session=s1");
    EXPECT_FALSE(s.requests[1].post);
    EXPECT_EQ(s.requests[2].cookie, "romm_session=s1");
}

TEST(RomMApi, WorksWithoutALoginSession) {
    for (int i = 0; i < 4; ++i) {
        SessionServer s;
        s.login_status = i == 0 ? 404 : i == 1 ? 401 : 200;
        s.unreachable = i == 2;
        s.sessions = false;
        EXPECT_NO_THROW(s.api.log_in());
        EXPECT_NO_THROW(s.api.get_platforms());
        s.api.get_platforms();
        ASSERT_EQ(s.requests.size(), 3u); // one login, not one for each request
        EXPECT_EQ(s.requests[2].cookie, "");
    }
}

TEST(RomMApi, LogsInAgainWhenTheServerDropsTheSession) {
    SessionServer s;
    s.api.log_in();
    s.live = "";
    s.api.get_platforms(); // answered, because the password goes along
    s.api.get_platforms();
    s.api.get_platforms();
    ASSERT_EQ(s.requests.size(), 5u);
    EXPECT_EQ(s.requests[2].path, "/api/login");
    EXPECT_EQ(s.requests[2].cookie, "");
    EXPECT_EQ(s.requests[3].cookie, "romm_session=s2");
    EXPECT_EQ(s.requests[4].cookie, "romm_session=s2");
}

TEST(RomMApi, KeepsTheSessionOverOtherCookies) {
    std::vector<std::string> cookies;
    RomMApi api("https://example.invalid", "test", "password",
                [&](const auto& url, const auto& headers, const auto&) {
                    auto r = response("[]");
                    if (url == "https://example.invalid/api/login")
                        r.headers["set-cookie"] = "romm_session=s1; path=/";
                    else
                        r.headers["set-cookie"] = "proxy=changes; path=/";
                    cookies.push_back(headers.count("Cookie") ? headers.at("Cookie") : "");
                    return r;
                });
    api.log_in();
    api.get_platforms();
    api.get_platforms();
    EXPECT_EQ(cookies, (std::vector<std::string>{"", "romm_session=s1", "romm_session=s1"}));
}

namespace {
// Fails the first login or, with `renewal`, the one after the session was lost.
void fail_login(SessionServer& s, bool renewal, const std::function<void()>& failure) {
    if (renewal) {
        s.lose_session();
        failure();
        s.api.get_platforms();
    } else {
        failure();
        s.api.log_in();
    }
    ASSERT_EQ(s.login_attempts(), 1);
    s.requests.clear();
    s.login_status = 200;
    s.unreachable = false;
    s.sessions = true;
}
} // namespace

TEST(RomMApi, TriesAFailedLoginAgainLater) {
    for (bool renewal : {false, true})
        for (int failure = 0; failure < 4; ++failure) {
            SCOPED_TRACE(std::to_string(failure) + (renewal ? " when renewing" : " at first"));
            SessionServer s;
            auto fail = [&] {
                s.login_status = failure == 0 ? 404 : failure == 1 ? 503 : 200;
                s.unreachable = failure == 2;
                s.sessions = failure != 3;
            };
            s.api.login_retry = std::chrono::milliseconds(0);
            fail_login(s, renewal, fail);
            s.api.get_platforms();
            s.api.get_platforms();
            EXPECT_EQ(s.login_attempts(), 1);
            EXPECT_EQ(s.requests.back().cookie, s.live);

            SessionServer waiting;
            waiting.login_status = 503;
            waiting.api.log_in();
            waiting.api.get_platforms();
            waiting.api.get_platforms();
            EXPECT_EQ(waiting.login_attempts(), 1);
        }
}

TEST(RomMApi, DoesNotRetryARejectedLogin) {
    for (bool renewal : {false, true})
        for (long status : {401L, 403L}) {
            SCOPED_TRACE(std::to_string(status) + (renewal ? " when renewing" : " at first"));
            SessionServer s;
            s.api.login_retry = std::chrono::milliseconds(0);
            fail_login(s, renewal, [&] { s.login_status = status; });
            s.api.get_platforms();
            s.api.get_platforms();
            EXPECT_EQ(s.login_attempts(), 0);
        }
}

TEST(RomMApi, ACancelledLoginIsNotAFailedOne) {
    SessionServer s;
    s.during_login = [](const auto&) { throw romm::HttpCancelled("Login cancelled"); };
    EXPECT_THROW(s.api.log_in(), romm::HttpCancelled);

    SessionServer lost;
    lost.lose_session();
    lost.during_login = s.during_login;
    EXPECT_THROW(lost.api.get_platforms(), romm::HttpCancelled);
    EXPECT_EQ(lost.requests.size(), 1u); // the login, and nothing with the password after it

    lost.during_login = [](const auto&) {};
    lost.api.get_platforms(); // logs in without waiting
    EXPECT_EQ(lost.requests.back().cookie, "romm_session=s2");
}

TEST(RomMApi, CancellingARequestStopsItsLogin) {
    SessionServer s;
    s.lose_session();
    bool cancelled = false;
    s.during_login = [&](const romm::HttpOptions& options) {
        cancelled = true;
        if (options.cancelled())
            throw romm::HttpCancelled("Login cancelled");
    };
    romm::HttpOptions options;
    options.cancelled = [&] { return cancelled; };
    EXPECT_THROW(s.api.content_range(5, "game.iso", {}, options), romm::HttpCancelled);
    EXPECT_EQ(s.requests.size(), 1u);
}
