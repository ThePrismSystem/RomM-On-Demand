#include "trace_file.hpp"
#include <gtest/gtest.h>
#include <random>
using romm::Trace;
using namespace std::chrono_literals;
namespace {
struct Recording : ::testing::Test {
    void SetUp() override {
        std::random_device random;
        path = std::filesystem::temp_directory_path() /
               ("romm-trace-" + std::to_string(random()) + "-" + std::to_string(random()));
    }
    void TearDown() override {
        trace.stop();
        std::error_code ignored;
        std::filesystem::remove(path, ignored);
    }
    void read(std::uint64_t file, std::uint64_t offset, std::uint32_t size) {
        Trace::Record r;
        r.kind = Trace::Kind::read;
        r.offset = offset;
        r.size = size;
        r.detail = Trace::ram;
        auto now = Trace::Clock::now();
        trace.add(r, file, now - 2ms, now);
    }
    std::filesystem::path path;
    Trace trace;
};
} // namespace
TEST_F(Recording, WritesTheHeaderAndTheRecords) {
    EXPECT_FALSE(trace.on());
    trace.start(path, {{"block_size", 4}});
    EXPECT_TRUE(trace.on());
    std::this_thread::sleep_for(3ms); // so that the read's start lies within the recording
    trace.file(101, 5000);
    read(101, 4096, 16);
    std::thread([&] { read(202, 0, 8); }).join();
    trace.stop();
    EXPECT_FALSE(trace.on());
    TraceFile f(path);
    EXPECT_EQ(f.header["block_size"], 4);
    auto files = f.of(Trace::Kind::file), reads = f.of(Trace::Kind::read);
    ASSERT_EQ(files.size(), 2u);
    EXPECT_EQ(files[0].offset, 5000u);
    EXPECT_EQ(files[0].size, 101u);
    EXPECT_EQ(files[1].size, 202u);
    ASSERT_EQ(reads.size(), 2u);
    EXPECT_EQ(reads[0].file, files[0].file);
    EXPECT_EQ(reads[1].file, files[1].file);
    EXPECT_NE(reads[0].file, reads[1].file);
    EXPECT_NE(reads[0].thread, reads[1].thread);
    EXPECT_EQ(reads[0].offset, 4096u);
    EXPECT_EQ(reads[0].size, 16u);
    EXPECT_EQ(reads[0].duration, 2000u);
    EXPECT_EQ(reads[0].detail, Trace::ram);
}
TEST_F(Recording, IgnoresWhatHappensWhileOff) {
    read(1, 0, 1);
    trace.start(path, {});
    trace.stop();
    read(1, 0, 1);
    EXPECT_TRUE(TraceFile(path).records.empty());
}
TEST_F(Recording, NotesASizeThatIsKnownLater) {
    trace.start(path, {});
    read(7, 0, 1);
    trace.file(7, 99);
    trace.file(7, 99);
    trace.stop();
    auto files = TraceFile(path).of(Trace::Kind::file);
    ASSERT_EQ(files.size(), 2u);
    EXPECT_EQ(files[0].file, files[1].file);
    EXPECT_EQ(files[1].offset, 99u);
}
TEST_F(Recording, StopsAtItsLimit) {
    trace.start(path, {}, 100 * sizeof(Trace::Record));
    for (int i = 0; i < 5000 && trace.on(); ++i) {
        read(1, i, 1);
        std::this_thread::sleep_for(1ms);
    }
    EXPECT_FALSE(trace.on());
    trace.stop();
    EXPECT_LE(std::filesystem::file_size(path), 100 * sizeof(Trace::Record));
    EXPECT_GT(TraceFile(path).records.size(), 50u);
}
TEST_F(Recording, CanBeReadWhileItRuns) {
    trace.start(path, {});
    read(1, 0, 1);
    for (int i = 0; i < 5000 && std::filesystem::file_size(path) < 80; ++i)
        std::this_thread::sleep_for(1ms);
    EXPECT_EQ(TraceFile(path).of(Trace::Kind::read).size(), 1u);
}
TEST_F(Recording, StartsANewFileEachTime) {
    trace.start(path, {});
    read(1, 0, 1);
    trace.start(path, {});
    read(2, 0, 1);
    trace.stop();
    auto files = TraceFile(path).of(Trace::Kind::file);
    ASSERT_EQ(files.size(), 1u);
    EXPECT_EQ(files[0].size, 2u);
}
TEST_F(Recording, ReportsAFileThatCannotBeWritten) {
    EXPECT_THROW(trace.start(path / "missing" / "x", {}), std::filesystem::filesystem_error);
    EXPECT_FALSE(trace.on());
}
TEST_F(Recording, KeepsRecordsFromManyThreads) {
    trace.start(path, {});
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t)
        threads.emplace_back([&, t] {
            for (int i = 0; i < 5000; ++i)
                read(t, i, 1);
        });
    for (auto& t : threads)
        t.join();
    trace.stop();
    TraceFile f(path);
    EXPECT_EQ(f.of(Trace::Kind::read).size(), 20000u);
    EXPECT_TRUE(f.of(Trace::Kind::lost).empty());
}
