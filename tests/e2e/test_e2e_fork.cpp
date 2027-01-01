// End-to-end tests of what only the fork has: the storage cache.
#include "e2e_env.hpp"

#include <string>

using e2e::Engine;
using e2e::Json;

class E2EFork : public e2e::Test {};

TEST_F(E2EFork, StorageCacheServesBytesAfterRestart) {
    const auto disk = folder_.path() / "storage";
    const std::string settings =
        Json{{"cache", {{"disk", {{"path", disk.u8string()}, {"max_size_mib", 64}}}}}}.dump();
    Json file;
    std::string expected;
    {
        Engine first(server_, folder_.path() / "first");
        ASSERT_EQ(romm_engine_set_settings(first.get(), settings.c_str()), ROMM_OK);
        ASSERT_EQ(first.sign_in(), ROMM_OK);
        ASSERT_EQ(first.connect(), ROMM_OK);
        file = first.files().at(0);
        expected = entry(file).at("sha1").get<std::string>();
        ASSERT_EQ(e2e::sha1(first.read_all(file)), expected);
    }
    Engine second(server_, folder_.path() / "second");
    ASSERT_EQ(romm_engine_set_settings(second.get(), settings.c_str()), ROMM_OK);
    ASSERT_EQ(second.sign_in(), ROMM_OK);
    ASSERT_EQ(second.connect(), ROMM_OK);
    const auto before = second.stats().at("cache");
    EXPECT_EQ(e2e::sha1(second.read_all(file)), expected);
    const auto after = second.stats().at("cache");
    EXPECT_EQ(after.at("http_requests"), before.at("http_requests")) << after.dump();
    EXPECT_GT(after.at("disk_hits").get<std::uint64_t>(),
              before.at("disk_hits").get<std::uint64_t>())
        << after.dump();
}
