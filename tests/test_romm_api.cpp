#include <gtest/gtest.h>
#include "romm_api.hpp"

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
