// End-to-end tests: the engine against a real RomM server with the library of
// ci/make_library.py. ci/romm-server.sh starts the server; without it the tests skip.
#include "e2e_env.hpp"

#include <algorithm>
#include <functional>
#include <set>
#include <string>
#include <tuple>

using e2e::Bytes;
using e2e::Engine;
using e2e::Json;

namespace {

constexpr std::uint64_t mib = std::uint64_t{1024} * 1024;

// Where a file is, how big it is and what it is.
using Listed = std::set<std::tuple<std::string, std::uint64_t, std::string>>;

Listed listed(const Json& files) {
    Listed out;
    for (const auto& f : files)
        out.emplace(f.at("virtual_path").get<std::string>(),
                    f.at("size_bytes").get<std::uint64_t>(), f.value("category", std::string()));
    return out;
}

// The manifest's files that `keep` accepts, as the engine should list them.
Listed expected(const Json& manifest, const std::function<bool(const Json&)>& keep) {
    Listed out;
    for (const auto& f : manifest.at("files"))
        if (keep(f))
            out.emplace(e2e::virtual_path(f), f.at("size").get<std::uint64_t>(),
                        f.at("kind").get<std::string>());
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

TEST(E2EHelpers, VirtualPathsFollowTheEngine) {
    EXPECT_EQ(e2e::virtual_path({{"path", "roms/ngc/Game/update/u.bin"}}),
              "/ngc/Game/update/u.bin");
    EXPECT_EQ(e2e::virtual_path({{"path", "bios/psx/bios.bin"}}), "/.firmware/psx/bios.bin");
}

class E2E : public e2e::Test {};

TEST_F(E2E, ConnectsOverApprovedHttp) {
    Engine refused(server_, folder_.path() / "refused");
    EXPECT_NE(refused.sign_in(0), ROMM_OK);
    Engine engine(server_, folder_.path() / "approved");
    ASSERT_EQ(engine.sign_in(1), ROMM_OK);
    EXPECT_EQ(engine.connect(1), ROMM_OK);
}

TEST_F(E2E, ListsEveryFileOfTheLibrary) {
    Engine engine(server_, folder_.path());
    ASSERT_EQ(engine.sign_in(), ROMM_OK);
    ASSERT_EQ(engine.connect(), ROMM_OK);
    const auto all = expected(server_.manifest, [](const Json&) { return true; });
    const auto content = engine.content();
    EXPECT_EQ(listed(content), all);
    EXPECT_EQ(content.size(), all.size());
    EXPECT_EQ(listed(engine.files()),
              expected(server_.manifest, [](const Json& f) { return f.at("kind") != "firmware"; }));
}

TEST_F(E2E, ReadsMatchTheManifest) {
    Engine engine(server_, folder_.path());
    ASSERT_EQ(engine.sign_in(), ROMM_OK);
    ASSERT_EQ(engine.connect(), ROMM_OK);
    for (const auto& f : engine.content())
        EXPECT_EQ(e2e::sha1(engine.read_all(f)), entry(f).at("sha1")) << f.dump();
}

TEST_F(E2E, PartialReadsAcrossBlockEdges) {
    Engine engine(server_, folder_.path());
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
    for (const std::string platform : {"ngc", "psx"}) {
        Engine engine(server_, folder_.path() / platform, ("[\"" + platform + "\"]").c_str());
        ASSERT_EQ(engine.sign_in(), ROMM_OK);
        ASSERT_EQ(engine.connect(), ROMM_OK);
        EXPECT_EQ(
            listed(engine.content()),
            expected(server_.manifest, [&](const Json& f) { return f.at("platform") == platform; }))
            << platform;
    }
}

TEST_F(E2E, ReconnectWithoutSyncKeepsTheCatalog) {
    Engine engine(server_, folder_.path());
    ASSERT_EQ(engine.sign_in(), ROMM_OK);
    ASSERT_EQ(engine.connect(1), ROMM_OK);
    const auto before = engine.content();
    ASSERT_EQ(romm_engine_disconnect(engine.get()), ROMM_OK);
    ASSERT_EQ(engine.connect(0), ROMM_OK);
    EXPECT_EQ(ids(engine.content()), ids(before));
    EXPECT_EQ(listed(engine.content()), listed(before));
}

TEST_F(E2E, RefreshPublishesTheSameCatalog) {
    Engine engine(server_, folder_.path());
    ASSERT_EQ(engine.sign_in(), ROMM_OK);
    ASSERT_EQ(engine.connect(1), ROMM_OK);
    const auto before = engine.content();
    int published = 0;
    ASSERT_EQ(romm_engine_refresh_catalog(engine.get(), 0, &published), ROMM_OK);
    EXPECT_EQ(published, 1);
    EXPECT_EQ(ids(engine.content()), ids(before));
    EXPECT_EQ(listed(engine.content()), listed(before));
}
