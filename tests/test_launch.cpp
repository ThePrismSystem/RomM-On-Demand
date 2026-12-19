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
    static std::string version(std::uint64_t id) {
        return id < 100 ? "v1-" + std::to_string(id) : "";
    }
    Order load() const {
        return LaunchOrder::load(path, version);
    }
    fs::path path;
};
} // namespace
TEST_F(LaunchTest, TheNewestLaunchComesFirst) {
    const Order newer{{7, 5}, {7, 1}, {8, 0}}, older{{7, 1}, {7, 2}, {7, 5}, {7, 3}, {7, 4}};
    EXPECT_EQ(LaunchOrder::merge(newer, older, 100),
              (Order{{7, 5}, {7, 1}, {8, 0}, {7, 2}, {7, 3}, {7, 4}}));
    EXPECT_EQ(LaunchOrder::merge(newer, older, 4), (Order{{7, 5}, {7, 1}, {8, 0}, {7, 2}}));
}
TEST_F(LaunchTest, KeepsTheOrderOnDisk) {
    const Order order{{7, 5}, {8, 0}, {7, 1}};
    LaunchOrder::save(path, order, version);
    EXPECT_EQ(load(), order);
}
TEST_F(LaunchTest, LeavesOutFilesThatChanged) {
    LaunchOrder::save(path, {{7, 5}, {8, 0}, {7, 1}}, version);
    EXPECT_EQ(LaunchOrder::load(path, [](std::uint64_t id) { return id == 8 ? "v2-8" : version(id); }),
              (Order{{7, 5}, {7, 1}}));
    EXPECT_EQ(LaunchOrder::load(path, [](std::uint64_t) { return ""; }), Order{});
}
TEST_F(LaunchTest, ReadsNothingFromADamagedFile) {
    EXPECT_EQ(load(), Order{});
    fs::create_directories(path.parent_path());
    for (const char* text : {"", "{", "[]", R"({"files": 3, "order": []})",
                             R"({"files": {"7": "v1-7"}, "order": [7]})",
                             R"({"files": {"x": "v1-7"}, "order": [7, 1]})",
                             R"({"files": {"7": "v1-7"}, "order": [7, -1]})"}) {
        std::ofstream(path) << text;
        EXPECT_EQ(load(), Order{}) << text;
    }
}
TEST_F(LaunchTest, RecordsTheFirstReads) {
    LaunchRecorder recorder(3);
    EXPECT_FALSE(recorder.read({7, 9})); // no game yet
    recorder.begin(path, {{7, 1}, {7, 2}}, version);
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
    recorder.begin(path, {{7, 500}}, version);
    for (std::uint64_t b = 0; b < LaunchRecorder::save_every; ++b)
        recorder.read({7, b});
    recorder.flush();
    const auto saved = load();
    ASSERT_EQ(saved.size(), LaunchRecorder::save_every + 1);
    EXPECT_EQ(saved.back(), (LaunchOrder::Key{7, 500}));
}
TEST_F(LaunchTest, SavesWhenTheEngineStops) {
    {
        LaunchRecorder recorder(1000);
        recorder.begin(path, {}, version);
        recorder.read({7, 3});
    }
    EXPECT_EQ(load(), (Order{{7, 3}}));
}
TEST_F(LaunchTest, ASessionWithoutReadsChangesNothing) {
    LaunchOrder::save(path, {{7, 5}}, version);
    LaunchRecorder recorder(1000);
    recorder.begin(path, {}, version);
    recorder.end();
    recorder.flush();
    EXPECT_EQ(load(), (Order{{7, 5}}));
}
TEST_F(LaunchTest, SurvivesAFolderItCannotWrite) {
    fs::create_directories(path.parent_path().parent_path());
    std::ofstream(path.parent_path()) << "a file where the folder belongs";
    LaunchRecorder recorder(1000);
    recorder.begin(path, {}, version);
    EXPECT_TRUE(recorder.read({7, 3}));
    recorder.end();
    recorder.flush();
    EXPECT_EQ(load(), Order{});
}
