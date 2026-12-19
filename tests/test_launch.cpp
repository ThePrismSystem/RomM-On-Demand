#include "disk_cache.hpp"
#include "launch.hpp"
#include <gtest/gtest.h>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <random>
#include <thread>
using namespace romm;
namespace fs = std::filesystem;
namespace {
using Order = LaunchOrder::Blocks;
class LaunchTest : public ::testing::Test {
  protected:
    void SetUp() override {
        std::random_device random;
        path = fs::temp_directory_path() /
               ("romm-launch-" + std::to_string(random()) + "-" + std::to_string(random())) / "7.json";
    }
    void TearDown() override {
        std::error_code ignored;
        fs::remove_all(path.parent_path(), ignored);
    }
    static std::string name(std::uint64_t id) {
        return id < 100 ? "game-" + std::to_string(id) : "";
    }
    void save(const Order& order) const {
        LaunchOrder::save(path, LaunchOrder::by_content(order, name));
    }
    // The saved order on a server that has the files 7 and 8.
    Order load() const {
        return LaunchOrder::match(LaunchOrder::load(path), {{name(7), 7}, {name(8), 8}});
    }
    fs::path path;
};
} // namespace
TEST_F(LaunchTest, TheNewestLaunchComesFirst) {
    // The files have other ids than the last time.
    const auto newer = LaunchOrder::by_content({{7, 5}, {7, 1}, {8, 0}}, name),
               older = LaunchOrder::by_content({{2, 9}, {3, 1}, {3, 2}, {3, 5}, {3, 3}},
                                               [](std::uint64_t id) { return name(id == 3 ? 7 : id); });
    const std::map<std::string, std::uint64_t> here{{name(7), 7}, {name(8), 8}, {name(2), 2}};
    const auto merged = [&](std::size_t limit) {
        return LaunchOrder::match(LaunchOrder::merge(newer, older, limit), here);
    };
    EXPECT_EQ(merged(100), (Order{{7, 5}, {7, 1}, {8, 0}, {2, 9}, {7, 2}, {7, 3}}));
    EXPECT_EQ(merged(5), (Order{{7, 5}, {7, 1}, {8, 0}, {2, 9}, {7, 2}}));
    EXPECT_EQ(LaunchOrder::merge(newer, older, 3).files, (std::vector<std::string>{name(7), name(8)}));
}
TEST_F(LaunchTest, KeepsTheOrderOnDisk) {
    const Order order{{7, 5}, {8, 0}, {7, 1}};
    save(order);
    EXPECT_EQ(load(), order);
}
TEST_F(LaunchTest, FindsTheFilesByTheirContent) {
    save({{7, 5}, {8, 0}, {7, 1}});
    const auto saved = LaunchOrder::load(path);
    EXPECT_EQ(LaunchOrder::match(saved, {{name(7), 30}, {name(8), 7}}), (Order{{30, 5}, {7, 0}, {30, 1}}));
    EXPECT_EQ(LaunchOrder::match(saved, {{name(7), 7}, {"another update", 8}}), (Order{{7, 5}, {7, 1}}));
    EXPECT_EQ(LaunchOrder::match(saved, {}), Order{});
}
TEST_F(LaunchTest, LeavesOutFilesWithUnknownContent) {
    save({{100, 4}, {7, 5}});
    EXPECT_EQ(LaunchOrder::load(path).files, std::vector<std::string>{name(7)});
    EXPECT_EQ(load(), (Order{{7, 5}}));
}
TEST_F(LaunchTest, NamesContentByItsHashAndSize) {
    const auto name = [](const BlockCache::Json& md5, std::uint64_t size, std::size_t block,
                         std::optional<BlockCache::Bytes> first = std::nullopt) {
        return DiskCache::content({{"file_id", 7}, {"size_bytes", size}, {"md5_hash", md5}}, block,
                                  first ? &*first : nullptr);
    };
    const std::string a = std::string(31, '0') + "a", b = std::string(31, '0') + "b";
    const BlockCache::Bytes start{1, 2, 3}, other{1, 2, 4};
    EXPECT_FALSE(name(a, 100, 4).empty());
    EXPECT_EQ(name(a, 100, 4), name(std::string(31, '0') + "A", 100, 4, start));
    EXPECT_NE(name(a, 100, 4), name(b, 100, 4));
    EXPECT_NE(name(a, 100, 4), name(a, 101, 4));
    EXPECT_NE(name(a, 100, 4), name(a, 100, 8));
    // Without a usable hash the first block counts. What a server sends is never part of a path.
    for (const BlockCache::Json& none : {BlockCache::Json(nullptr), BlockCache::Json(""), BlockCache::Json(5),
                                         BlockCache::Json("../../../../../../../../../../xx")}) {
        EXPECT_EQ(name(none, 100, 4), "") << none;
        EXPECT_EQ(name(none, 100, 4, start).find_first_of("./"), std::string::npos) << none;
        EXPECT_NE(name(none, 100, 4, start), name(none, 100, 4, other)) << none;
        EXPECT_NE(name(none, 100, 4, start), name(none, 101, 4, start)) << none;
        EXPECT_NE(name(none, 100, 4, start), name(none, 100, 8, start)) << none;
    }
}
TEST_F(LaunchTest, ReadsNothingFromADamagedFile) {
    EXPECT_EQ(load(), Order{});
    fs::create_directories(path.parent_path());
    for (const char* text : {"", "{", "[]", R"({"files": 3, "order": []})",
                             R"({"files": ["game-7"], "order": [0]})",
                             R"({"files": ["game-7"], "order": [1, 1]})",
                             R"({"files": [7], "order": [0, 1]})",
                             R"({"files": ["game-7"], "order": [0, -1]})",
                             // As saved before files were found by their content.
                             R"({"files": {"7": "game-7"}, "order": [7, 1]})"}) {
        std::ofstream(path) << text;
        EXPECT_EQ(load(), Order{}) << text;
    }
}
TEST_F(LaunchTest, RecordsTheFirstReads) {
    LaunchRecorder recorder(3);
    EXPECT_FALSE(recorder.read({7, 9})); // no game yet
    recorder.begin(path, LaunchOrder::by_content({{7, 1}, {7, 2}}, name), name);
    EXPECT_TRUE(recorder.read({7, 5}));
    EXPECT_TRUE(recorder.read({7, 2}));
    EXPECT_TRUE(recorder.read({7, 5}));
    EXPECT_TRUE(recorder.read({7, 6}));
    EXPECT_FALSE(recorder.read({7, 8})); // after the launch
    EXPECT_TRUE(recorder.read({7, 6}));
    recorder.end();
    EXPECT_FALSE(recorder.read({7, 5}));
    recorder.flush();
    EXPECT_EQ(load(), (Order{{7, 5}, {7, 2}, {7, 6}}));
}
TEST_F(LaunchTest, SavesWhileTheGameRuns) {
    LaunchRecorder recorder(1000);
    recorder.begin(path, LaunchOrder::by_content({{7, 500}}, name), name);
    for (std::uint64_t b = 0; b < LaunchRecorder::save_every; ++b)
        recorder.read({7, b});
    recorder.flush();
    const auto saved = load();
    ASSERT_EQ(saved.size(), LaunchRecorder::save_every + 1);
    EXPECT_EQ(saved.back(), (LaunchOrder::Key{7, 500}));
}
TEST_F(LaunchTest, SavesAnOrderThatBecomesKnownLater) {
    LaunchRecorder r(10);
    r.known(LaunchOrder::by_content({{7, 9}}, name)); // no game runs
    r.flush();
    EXPECT_TRUE(load().empty());
    r.begin(path, {}, name);
    r.read({7, 1});
    r.known(LaunchOrder::by_content({{8, 3}, {7, 1}}, name));
    r.flush();
    EXPECT_EQ(load(), (Order{{7, 1}, {8, 3}}));
}
TEST_F(LaunchTest, SavesWhenTheEngineStops) {
    {
        LaunchRecorder recorder(1000);
        recorder.begin(path, {}, name);
        recorder.read({7, 3});
    }
    EXPECT_EQ(load(), (Order{{7, 3}}));
}
TEST_F(LaunchTest, ASessionWithoutReadsChangesNothing) {
    save({{7, 5}});
    LaunchRecorder recorder(1000);
    recorder.begin(path, {}, name);
    recorder.end();
    recorder.flush();
    EXPECT_EQ(load(), (Order{{7, 5}}));
}
TEST_F(LaunchTest, SurvivesAFolderItCannotWrite) {
    fs::create_directories(path.parent_path().parent_path());
    std::ofstream(path.parent_path()) << "a file where the folder belongs";
    LaunchRecorder recorder(1000);
    recorder.begin(path, {}, name);
    EXPECT_TRUE(recorder.read({7, 3}));
    recorder.end();
    recorder.flush();
    EXPECT_EQ(load(), Order{});
}
