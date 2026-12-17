// SPDX-License-Identifier: GPL-2.0-or-later

#include <chrono>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "RomMStreamStats.h"

using namespace std::chrono_literals;
using RomM::FileSample;
using RomM::StreamStats;

namespace
{
constexpr std::uint64_t MIB = 1024 * 1024;
constexpr std::uint64_t GIB = 1024 * MIB;

std::vector<std::string> Texts(const std::vector<RomM::Line>& lines)
{
  std::vector<std::string> texts;
  for (const RomM::Line& line : lines)
    texts.push_back(line.text);
  return texts;
}

bool Has(const std::vector<RomM::Line>& lines, const std::string& text)
{
  for (const RomM::Line& line : lines)
    if (line.text == text)
      return true;
  return false;
}

FileSample Sample()
{
  FileSample sample;
  sample.file_size = 1000 * MIB;
  sample.cached_bytes = 250 * MIB;
  sample.total_cached_bytes = 1 * GIB;
  sample.max_cached_bytes = 6 * GIB;
  sample.disk_usable = true;
  sample.disk_cached_bytes = 500 * MIB;
  sample.total_disk_bytes = 3 * GIB;
  sample.max_disk_bytes = 12 * GIB;
  return sample;
}
}  // namespace

TEST(RomMStreamStats, ParsesTheEngineFileStats)
{
  const auto sample = RomM::ParseFileSample(
      R"({"cached_bytes":262144000,"downloading":true,"http_requests":10,"http_time_ms":500,)"
      R"("http_errors":1,"total_cached_bytes":1073741824,"max_cached_bytes":6442450944,)"
      R"("total_downloaded_bytes":42,"disk_cached_bytes":7,"total_disk_bytes":8,)"
      R"("max_disk_bytes":9,"disk_usable":true,"nested":{"cached_bytes":1},"list":[1,"x"]})",
      1000 * MIB);
  ASSERT_TRUE(sample);
  EXPECT_EQ(sample->file_size, 1000 * MIB);
  EXPECT_EQ(sample->cached_bytes, 262144000u);
  EXPECT_TRUE(sample->downloading);
  EXPECT_EQ(sample->http_requests, 10u);
  EXPECT_EQ(sample->http_time_ms, 500u);
  EXPECT_EQ(sample->http_errors, 1u);
  EXPECT_EQ(sample->max_cached_bytes, 6 * GIB);
  EXPECT_EQ(sample->total_downloaded_bytes, 42u);
  EXPECT_EQ(sample->disk_cached_bytes, 7u);
  EXPECT_EQ(sample->total_disk_bytes, 8u);
  EXPECT_EQ(sample->max_disk_bytes, 9u);
  EXPECT_TRUE(sample->disk_usable);
}

TEST(RomMStreamStats, RejectsWhatIsNotAJsonObject)
{
  EXPECT_FALSE(RomM::ParseFileSample("", 1));
  EXPECT_FALSE(RomM::ParseFileSample("[1,2]", 1));
  EXPECT_FALSE(RomM::ParseFileSample(R"({"cached_bytes":)", 1));
  EXPECT_FALSE(RomM::ParseFileSample(R"({"a":1} trailing)", 1));
}

TEST(RomMStreamStats, NoLinesBeforeTheFirstSample)
{
  StreamStats stats;
  EXPECT_TRUE(stats.Lines(StreamStats::Clock::now()).empty());
}

TEST(RomMStreamStats, ShowsTheGameInMemoryAndTheDownloadSpeed)
{
  StreamStats stats;
  const auto start = StreamStats::Clock::time_point(100s);
  FileSample first = Sample();
  stats.Sampled(first, start);
  FileSample second = first;
  second.total_downloaded_bytes = 20 * MIB;
  second.downloading = true;
  stats.Sampled(second, start + 2s);

  const auto lines = stats.Lines(start + 2s);
  EXPECT_EQ(lines.at(0).text, "Game in memory: 250 / 1000 MB (25%)");
  EXPECT_EQ(lines.at(1).text, "Download: 10.0 MB/s (full download running)");
}

TEST(RomMStreamStats, CountsReadsThatKeptTheGameWaiting)
{
  StreamStats stats;
  const auto start = StreamStats::Clock::time_point(100s);
  stats.Sampled(Sample(), start);
  stats.ReadStarted(start);
  stats.ReadFinished(start, start + 5ms);
  stats.ReadStarted(start + 1s);
  stats.ReadFinished(start + 1s, start + 1s + 120ms);

  const auto lines = stats.Lines(start + 4s);
  EXPECT_TRUE(Has(lines, "Network: not waiting"));
  EXPECT_TRUE(Has(lines, "Waits over 20 ms: 1, longest 120 ms, total 0.1 s"));
  EXPECT_TRUE(Has(lines, "Last wait: 120 ms, 2 s ago"));
}

TEST(RomMStreamStats, FlagsASlowReadInProgress)
{
  StreamStats stats;
  const auto start = StreamStats::Clock::time_point(100s);
  stats.Sampled(Sample(), start);
  stats.ReadStarted(start);
  const auto lines = stats.Lines(start + 50ms);
  bool found = false;
  for (const RomM::Line& line : lines)
    if (line.text == "Network: waiting 50 ms")
      found = line.warning;
  EXPECT_TRUE(found) << testing::PrintToString(Texts(lines));
}

TEST(RomMStreamStats, PanelShowsStorageCacheUse)
{
  StreamStats stats;
  const auto start = StreamStats::Clock::time_point(100s);
  stats.Sampled(Sample(), start);
  const auto lines = stats.Lines(start);
  EXPECT_TRUE(Has(lines, "RAM cache: 1.0 / 6.0 GB")) << testing::PrintToString(Texts(lines));
  EXPECT_TRUE(Has(lines, "Storage cache: 3.0 / 12.0 GB (this game 500 MB)"))
      << testing::PrintToString(Texts(lines));
}

TEST(RomMStreamStats, PanelSaysWhenStorageIsUnavailable)
{
  StreamStats stats;
  FileSample sample = Sample();
  sample.disk_usable = false;
  sample.max_disk_bytes = 0;
  stats.Sampled(sample, StreamStats::Clock::time_point(100s));
  const auto lines = stats.Lines(StreamStats::Clock::time_point(100s));
  bool found = false;
  for (const RomM::Line& line : lines)
    if (line.text == "Storage cache: unavailable")
      found = line.warning;
  EXPECT_TRUE(found) << testing::PrintToString(Texts(lines));
}

TEST(RomMStreamStats, AGameFullyOnStorageNeedsNoDownload)
{
  StreamStats stats;
  FileSample sample = Sample();
  sample.disk_cached_bytes = sample.file_size;
  stats.Sampled(sample, StreamStats::Clock::time_point(100s));
  const auto lines = stats.Lines(StreamStats::Clock::time_point(100s));
  EXPECT_EQ(lines.at(1).text, "Download: 0.0 MB/s (game fully stored)");
}

TEST(RomMStreamStats, JoinsLinesForThePanel)
{
  EXPECT_EQ(RomM::JoinLines({{"a"}, {"b", true}}), "a\nb");
  EXPECT_EQ(RomM::JoinLines({}), "");
}
