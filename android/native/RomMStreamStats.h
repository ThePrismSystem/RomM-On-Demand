// SPDX-License-Identifier: GPL-2.0-or-later

// The lines of the RomM streaming stats panel for the game being played, worked out from polls
// of the engine and from timed reads. No JNI or engine calls, so it can be tested anywhere.

#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace RomM
{
struct Line
{
  std::string text;
  bool warning = false;
};

// The panel's text as one string, a line per row.
std::string JoinLines(const std::vector<Line>& lines);

// One poll of romm_engine_file_stats for the game being played.
struct FileSample
{
  std::uint64_t file_size = 0;
  std::uint64_t cached_bytes = 0;
  bool downloading = false;
  std::uint64_t http_requests = 0;
  std::uint64_t http_time_ms = 0;
  std::uint64_t http_errors = 0;
  std::uint64_t total_cached_bytes = 0;
  std::uint64_t max_cached_bytes = 0;
  std::uint64_t total_downloaded_bytes = 0;
  std::uint64_t disk_cached_bytes = 0;
  std::uint64_t total_disk_bytes = 0;
  std::uint64_t max_disk_bytes = 0;
  bool disk_usable = false;
};

std::optional<FileSample> ParseFileSample(std::string_view json, std::uint64_t file_size);

class StreamStats
{
public:
  using Clock = std::chrono::steady_clock;

  // A read slower than this kept the game waiting on the network long enough to risk a dropped
  // frame.
  static constexpr std::chrono::milliseconds WAIT_THRESHOLD{20};

  // Forgets everything: a game is booting.
  void Reset();

  // Reads may come from several threads; only the latest read is shown as in progress.
  void ReadStarted(Clock::time_point at);
  void ReadFinished(Clock::time_point started, Clock::time_point finished);

  void Sampled(const FileSample& sample, Clock::time_point at);

  std::vector<Line> Lines(Clock::time_point now) const;

  // The download speed between the last two samples, over all files.
  double BytesPerSecond() const;

private:
  std::atomic<Clock::rep> m_read_started{0};

  mutable std::mutex m_mutex;
  std::optional<FileSample> m_sample;
  Clock::time_point m_sampled_at{};
  double m_bytes_per_second = 0;
  std::uint64_t m_waits = 0;
  Clock::duration m_longest_wait{};
  Clock::duration m_total_wait{};
  Clock::duration m_last_wait{};
  Clock::time_point m_last_wait_at{};
};
}  // namespace RomM
