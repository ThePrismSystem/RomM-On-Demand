// End-to-end tests: the engine against a real RomM server with the library of
// ci/make_library.py. ci/romm-server.sh starts the server; without it the tests skip.
#include "e2e_env.hpp"

#include <algorithm>
#include <set>
#include <string>
#include <utility>

using e2e::Bytes;
using e2e::Engine;
using e2e::Json;

namespace {

constexpr std::uint64_t mib = 1024 * 1024;

std::set<std::pair<std::string, std::uint64_t>> names_and_sizes(const Json& files) {
    std::set<std::pair<std::string, std::uint64_t>> out;
    for (const auto& f : files)
        out.emplace(f.at("filename").get<std::string>(), f.at("size_bytes").get<std::uint64_t>());
    return out;
}

std::set<std::uint64_t> ids(const Json& files) {
    std::set<std::uint64_t> out;
    for (const auto& f : files)
        out.insert(f.at("file_id").get<std::uint64_t>());
    return out;
}

} // namespace

TEST(E2EHelpers, Sha1MatchesTheStandardVectors) {
    EXPECT_EQ(e2e::sha1({}), "da39a3ee5e6b4b0d3255bfef95601890afd80709");
    EXPECT_EQ(e2e::sha1({'a', 'b', 'c'}), "a9993e364706816aba3e25717850c26c9cd0d89d");
    EXPECT_EQ(e2e::sha1(Bytes(1000000, 'a')), "34aa973cd4c4daa4f61eeb2bdbad27316534016f");
}

class E2E : public e2e::Test {};

TEST_F(E2E, ConnectsOverApprovedHttp) {
    Engine refused(*server_, folder_.path() / "refused");
    EXPECT_NE(refused.sign_in(0), ROMM_OK);
    Engine engine(*server_, folder_.path() / "approved");
    ASSERT_EQ(engine.sign_in(1), ROMM_OK);
    EXPECT_EQ(engine.connect(1), ROMM_OK);
}

TEST_F(E2E, ListsEveryFileOfTheLibrary) {
    Engine engine(*server_, folder_.path());
    ASSERT_EQ(engine.sign_in(), ROMM_OK);
    ASSERT_EQ(engine.connect(), ROMM_OK);
    std::set<std::pair<std::string, std::uint64_t>> all, games;
    for (const auto& f : server_->manifest.at("files")) {
        const auto path = f.at("path").get<std::string>();
        std::pair<std::string, std::uint64_t> file{path.substr(path.rfind('/') + 1),
                                                   f.at("size").get<std::uint64_t>()};
        all.insert(file);
        if (f.at("kind") != "firmware")
            games.insert(file);
    }
    const auto content = engine.content();
    EXPECT_EQ(names_and_sizes(content), all);
    EXPECT_EQ(content.size(), all.size());
    for (const auto& f : content)
        EXPECT_EQ(f.value("category", "") == "firmware", entry(f).at("kind") == "firmware")
            << f.dump();
    EXPECT_EQ(names_and_sizes(engine.files()), games);
}

TEST_F(E2E, ReadsMatchTheManifest) {
    Engine engine(*server_, folder_.path());
    ASSERT_EQ(engine.sign_in(), ROMM_OK);
    ASSERT_EQ(engine.connect(), ROMM_OK);
    for (const auto& f : engine.content())
        EXPECT_EQ(e2e::sha1(engine.read_all(f)), entry(f).at("sha1")) << f.dump();
}

TEST_F(E2E, PartialReadsAcrossBlockEdges) {
    Engine engine(*server_, folder_.path());
    ASSERT_EQ(engine.sign_in(), ROMM_OK);
    ASSERT_EQ(engine.connect(), ROMM_OK);
    const auto content = engine.content();
    const auto big = std::max_element(content.begin(), content.end(), [](auto& a, auto& b) {
        return a.at("size_bytes").template get<std::uint64_t>() <
               b.at("size_bytes").template get<std::uint64_t>();
    });
    ASSERT_NE(big, content.end());
    const auto size = big->at("size_bytes").get<std::uint64_t>();
    ASSERT_GT(size, 5 * mib);
    const auto id = big->at("file_id").get<std::uint64_t>();
    const Bytes whole = engine.read_all(*big);
    ASSERT_EQ(e2e::sha1(whole), entry(*big).at("sha1"));
    auto slice = [&](std::uint64_t offset, std::size_t count) {
        return Bytes(whole.begin() + static_cast<std::ptrdiff_t>(offset),
                     whole.begin() + static_cast<std::ptrdiff_t>(offset + count));
    };
    EXPECT_EQ(engine.read(id, mib - 5, 10), slice(mib - 5, 10));
    EXPECT_EQ(engine.read(id, size - 3, 3), slice(size - 3, 3));
    EXPECT_EQ(engine.read(id, size - 3, 10), slice(size - 3, 3));
}

TEST_F(E2E, PlatformListLimitsFilesAndFirmware) {
    Engine engine(*server_, folder_.path(), R"(["ngc"])");
    ASSERT_EQ(engine.sign_in(), ROMM_OK);
    ASSERT_EQ(engine.connect(), ROMM_OK);
    std::set<std::pair<std::string, std::uint64_t>> ngc;
    for (const auto& f : server_->manifest.at("files")) {
        if (f.at("platform") != "ngc")
            continue;
        const auto path = f.at("path").get<std::string>();
        ngc.emplace(path.substr(path.rfind('/') + 1), f.at("size").get<std::uint64_t>());
    }
    const auto content = engine.content();
    EXPECT_EQ(names_and_sizes(content), ngc);
    for (const auto& f : content)
        EXPECT_NE(f.value("category", ""), "firmware") << f.dump();
}

TEST_F(E2E, ReconnectWithoutSyncKeepsTheCatalog) {
    Engine engine(*server_, folder_.path());
    ASSERT_EQ(engine.sign_in(), ROMM_OK);
    ASSERT_EQ(engine.connect(1), ROMM_OK);
    const auto before = engine.content();
    ASSERT_EQ(romm_engine_disconnect(engine.get()), ROMM_OK);
    ASSERT_EQ(engine.connect(0), ROMM_OK);
    EXPECT_EQ(ids(engine.content()), ids(before));
    EXPECT_EQ(names_and_sizes(engine.content()), names_and_sizes(before));
}

TEST_F(E2E, RefreshPublishesTheSameCatalog) {
    Engine engine(*server_, folder_.path());
    ASSERT_EQ(engine.sign_in(), ROMM_OK);
    ASSERT_EQ(engine.connect(1), ROMM_OK);
    const auto before = engine.content();
    int published = 0;
    ASSERT_EQ(romm_engine_refresh_catalog(engine.get(), 0, &published), ROMM_OK);
    EXPECT_EQ(published, 1);
    EXPECT_EQ(ids(engine.content()), ids(before));
    EXPECT_EQ(names_and_sizes(engine.content()), names_and_sizes(before));
}
