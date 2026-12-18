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

// Moved from dolphin-romm's own tests of the panel.
namespace
{
using namespace std::chrono_literals;
using Clock = RomM::StreamStats::Clock;
using DolphinLines = std::vector<RomM::Line>;

const Clock::time_point T0 = Clock::time_point{} + 1h;

RomM::FileSample PlayingSample(std::uint64_t cached = 700 * MIB, std::uint64_t downloaded = 100 * MIB)
{
  RomM::FileSample sample;
  sample.file_size = 1400 * MIB;
  sample.cached_bytes = cached;
  sample.downloading = true;
  sample.http_requests = 100;
  sample.http_time_ms = 4500;
  sample.total_cached_bytes = GIB + GIB / 2;
  sample.max_cached_bytes = 2 * GIB;
  sample.total_downloaded_bytes = downloaded;
  return sample;
}

// The line starting with `start`, or an empty line when there is none.
RomM::Line Find(const DolphinLines& lines, const std::string& start)
{
  for (const RomM::Line& line : lines)
  {
    if (line.text.rfind(start, 0) == 0)
      return line;
  }
  return {};
}
}  // namespace

TEST(RomMStreamStats, RoundsTheShareInMemoryDown)
{
  RomM::StreamStats stats;
  stats.Sampled(PlayingSample(1399 * MIB), T0);
  EXPECT_EQ(Find(stats.Lines(T0), "Game in memory").text, "Game in memory: 1399 / 1400 MB (99%)");
}

TEST(RomMStreamStats, DownloadSpeedComesFromTheLastTwoSamples)
{
  RomM::StreamStats stats;
  stats.Sampled(PlayingSample(700 * MIB, 100 * MIB), T0);
  EXPECT_EQ(Find(stats.Lines(T0), "Download").text, "Download: 0.0 MB/s (full download running)");
  stats.Sampled(PlayingSample(710 * MIB, 110 * MIB), T0 + 500ms);
  EXPECT_EQ(Find(stats.Lines(T0 + 500ms), "Download").text,
            "Download: 20.0 MB/s (full download running)");
}

TEST(RomMStreamStats, SaysWhenTheWholeGameIsInMemory)
{
  RomM::StreamStats stats;
  RomM::FileSample sample = PlayingSample(1400 * MIB);
  sample.downloading = false;
  stats.Sampled(sample, T0);
  EXPECT_EQ(Find(stats.Lines(T0), "Download").text, "Download: 0.0 MB/s (game fully in memory)");
}

TEST(RomMStreamStats, SaysWhenTheFullDownloadIsOff)
{
  RomM::StreamStats stats;
  RomM::FileSample sample = PlayingSample();
  sample.downloading = false;
  stats.Sampled(sample, T0);
  EXPECT_EQ(Find(stats.Lines(T0), "Download").text, "Download: 0.0 MB/s (full download off)");
}

TEST(RomMStreamStats, FastReadsAreNotWaits)
{
  RomM::StreamStats stats;
  stats.Sampled(PlayingSample(), T0);
  stats.ReadStarted(T0);
  stats.ReadFinished(T0, T0 + 5ms);
  const DolphinLines lines = stats.Lines(T0 + 1s);
  EXPECT_EQ(Find(lines, "Network").text, "Network: not waiting");
  EXPECT_FALSE(Find(lines, "Network").warning);
  EXPECT_EQ(Find(lines, "Waits").text, "Waits over 20 ms: none");
  EXPECT_EQ(Find(lines, "Last wait").text, "");
}

TEST(RomMStreamStats, ShowsAReadWaitingOnTheNetwork)
{
  RomM::StreamStats stats;
  stats.Sampled(PlayingSample(), T0);
  stats.ReadStarted(T0);
  EXPECT_EQ(Find(stats.Lines(T0 + 10ms), "Network").text, "Network: not waiting");
  const RomM::Line waiting = Find(stats.Lines(T0 + 340ms), "Network");
  EXPECT_EQ(waiting.text, "Network: waiting 340 ms");
  EXPECT_TRUE(waiting.warning);
}

TEST(RomMStreamStats, CountsSlowReads)
{
  RomM::StreamStats stats;
  stats.Sampled(PlayingSample(), T0);
  stats.ReadStarted(T0);
  stats.ReadFinished(T0, T0 + 100ms);
  stats.ReadStarted(T0 + 1s);
  stats.ReadFinished(T0 + 1s, T0 + 1s + 420ms);
  const DolphinLines lines = stats.Lines(T0 + 4500ms);
  EXPECT_EQ(Find(lines, "Network").text, "Network: not waiting");
  EXPECT_EQ(Find(lines, "Waits").text, "Waits over 20 ms: 2, longest 420 ms, total 0.5 s");
  EXPECT_EQ(Find(lines, "Last wait").text, "Last wait: 420 ms, 3 s ago");
}

TEST(RomMStreamStats, ShowsRequestsAndCache)
{
  RomM::StreamStats stats;
  stats.Sampled(PlayingSample(), T0);
  const DolphinLines lines = stats.Lines(T0);
  EXPECT_EQ(Find(lines, "Requests").text, "Requests: 100, avg 45 ms, errors 0");
  EXPECT_FALSE(Find(lines, "Requests").warning);
  EXPECT_EQ(Find(lines, "RAM cache").text, "RAM cache: 1.5 / 2.0 GB");
}

TEST(RomMStreamStats, WarnsAboutRequestErrors)
{
  RomM::StreamStats stats;
  RomM::FileSample sample = PlayingSample();
  sample.http_errors = 2;
  stats.Sampled(sample, T0);
  EXPECT_TRUE(Find(stats.Lines(T0), "Requests").warning);
}

TEST(RomMStreamStats, ResetForgetsTheLastGame)
{
  RomM::StreamStats stats;
  stats.Sampled(PlayingSample(), T0);
  stats.ReadStarted(T0);
  stats.ReadFinished(T0, T0 + 100ms);
  stats.ReadStarted(T0 + 1s);
  stats.Reset();
  EXPECT_TRUE(stats.Lines(T0 + 2s).empty());
  stats.Sampled(PlayingSample(), T0 + 2s);
  const DolphinLines lines = stats.Lines(T0 + 3s);
  EXPECT_EQ(Find(lines, "Network").text, "Network: not waiting");
  EXPECT_EQ(Find(lines, "Waits").text, "Waits over 20 ms: none");
  EXPECT_EQ(Find(lines, "Download").text, "Download: 0.0 MB/s (full download running)");
}
