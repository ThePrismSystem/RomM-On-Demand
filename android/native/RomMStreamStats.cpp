// SPDX-License-Identifier: GPL-2.0-or-later

#include "RomMStreamStats.h"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>

namespace RomM
{
namespace
{
constexpr double MIB = 1024.0 * 1024.0;
constexpr double GIB = 1024.0 * MIB;

long long Milliseconds(StreamStats::Clock::duration duration)
{
  return std::chrono::duration_cast<std::chrono::milliseconds>(duration).count();
}

double Seconds(StreamStats::Clock::duration duration)
{
  return std::chrono::duration<double>(duration).count();
}

std::string Format(const char* format, ...)
{
  char buffer[256];
  va_list args;
  va_start(args, format);
  std::vsnprintf(buffer, sizeof(buffer), format, args);
  va_end(args);
  return buffer;
}

// What follows a member's name in the flat JSON object the engine writes; empty without it.
std::string_view Member(std::string_view json, std::string_view key)
{
  const std::string name = '"' + std::string(key) + "\":";
  const std::size_t at = json.find(name);
  return at == std::string_view::npos ? std::string_view{} : json.substr(at + name.size());
}

std::uint64_t Number(std::string_view json, std::string_view key)
{
  return std::strtoull(std::string(Member(json, key)).c_str(), nullptr, 10);
}

bool Bool(std::string_view json, std::string_view key)
{
  return Member(json, key).substr(0, 4) == "true";
}
}  // namespace

std::string JoinLines(const std::vector<Line>& lines)
{
  std::string text;
  for (const Line& line : lines)
  {
    if (!text.empty())
      text.push_back('\n');
    text += line.text;
  }
  return text;
}

std::optional<FileSample> ParseFileSample(std::string_view json, std::uint64_t file_size)
{
  if (json.size() < 2 || json.front() != '{' || json.back() != '}')
    return std::nullopt;

  FileSample sample;
  sample.file_size = file_size;
  sample.cached_bytes = Number(json, "cached_bytes");
  sample.downloading = Bool(json, "downloading");
  sample.http_requests = Number(json, "http_requests");
  sample.http_time_ms = Number(json, "http_time_ms");
  sample.http_errors = Number(json, "http_errors");
  sample.total_cached_bytes = Number(json, "total_cached_bytes");
  sample.max_cached_bytes = Number(json, "max_cached_bytes");
  sample.total_downloaded_bytes = Number(json, "total_downloaded_bytes");
  sample.disk_cached_bytes = Number(json, "disk_cached_bytes");
  sample.total_disk_bytes = Number(json, "total_disk_bytes");
  sample.max_disk_bytes = Number(json, "max_disk_bytes");
  sample.disk_usable = Bool(json, "disk_usable");
  return sample;
}

void StreamStats::Reset()
{
  m_read_started.store(0);
  std::lock_guard lock(m_mutex);
  m_sample.reset();
  m_sampled_at = {};
  m_bytes_per_second = 0;
  m_waits = 0;
  m_longest_wait = {};
  m_total_wait = {};
  m_last_wait = {};
  m_last_wait_at = {};
}

void StreamStats::ReadStarted(Clock::time_point at)
{
  m_read_started.store(at.time_since_epoch().count());
}

void StreamStats::ReadFinished(Clock::time_point started, Clock::time_point finished)
{
  Clock::rep expected = started.time_since_epoch().count();
  m_read_started.compare_exchange_strong(expected, 0);

  const Clock::duration took = finished - started;
  if (took < WAIT_THRESHOLD)
    return;
  std::lock_guard lock(m_mutex);
  ++m_waits;
  m_total_wait += took;
  m_longest_wait = std::max(m_longest_wait, took);
  m_last_wait = took;
  m_last_wait_at = finished;
}

void StreamStats::Sampled(const FileSample& sample, Clock::time_point at)
{
  std::lock_guard lock(m_mutex);
  if (m_sample && at > m_sampled_at &&
      sample.total_downloaded_bytes >= m_sample->total_downloaded_bytes)
  {
    m_bytes_per_second = (sample.total_downloaded_bytes - m_sample->total_downloaded_bytes) /
                         Seconds(at - m_sampled_at);
  }
  m_sample = sample;
  m_sampled_at = at;
}

double StreamStats::BytesPerSecond() const
{
  std::lock_guard lock(m_mutex);
  return m_bytes_per_second;
}

std::vector<Line> StreamStats::Lines(Clock::time_point now) const
{
  std::lock_guard lock(m_mutex);
  if (!m_sample)
    return {};
  const FileSample& sample = *m_sample;
  const auto mib = [](std::uint64_t bytes) { return static_cast<unsigned long long>(bytes / static_cast<std::uint64_t>(MIB)); };
  std::vector<Line> lines;

  const std::uint64_t percent = sample.file_size ? sample.cached_bytes * 100 / sample.file_size : 0;
  lines.push_back({Format("Game in memory: %llu / %llu MB (%llu%%)", mib(sample.cached_bytes),
                          mib(sample.file_size), static_cast<unsigned long long>(percent))});

  const char* const download =
      sample.downloading                          ? "full download running" :
      sample.cached_bytes >= sample.file_size     ? "game fully in memory" :
      sample.disk_cached_bytes >= sample.file_size ? "game fully stored" :
                                                     "full download off";
  lines.push_back({Format("Download: %.1f MB/s (%s)", m_bytes_per_second / MIB, download)});

  const Clock::rep started = m_read_started.load();
  const Clock::duration waiting =
      started ? now - Clock::time_point(Clock::duration(started)) : Clock::duration{};
  if (started && waiting >= WAIT_THRESHOLD)
    lines.push_back({Format("Network: waiting %lld ms", Milliseconds(waiting)), true});
  else
    lines.push_back({"Network: not waiting"});

  const long long threshold = WAIT_THRESHOLD.count();
  if (m_waits == 0)
  {
    lines.push_back({Format("Waits over %lld ms: none", threshold)});
  }
  else
  {
    lines.push_back({Format("Waits over %lld ms: %llu, longest %lld ms, total %.1f s", threshold,
                            static_cast<unsigned long long>(m_waits), Milliseconds(m_longest_wait),
                            Seconds(m_total_wait))});
    lines.push_back(
        {Format("Last wait: %lld ms, %lld s ago", Milliseconds(m_last_wait),
                static_cast<long long>(
                    std::chrono::duration_cast<std::chrono::seconds>(now - m_last_wait_at).count()))});
  }

  const std::uint64_t average = sample.http_requests ? sample.http_time_ms / sample.http_requests : 0;
  lines.push_back({Format("Requests: %llu, avg %llu ms, errors %llu",
                          static_cast<unsigned long long>(sample.http_requests),
                          static_cast<unsigned long long>(average),
                          static_cast<unsigned long long>(sample.http_errors)),
                   sample.http_errors > 0});
  lines.push_back({Format("RAM cache: %.1f / %.1f GB", sample.total_cached_bytes / GIB,
                          sample.max_cached_bytes / GIB)});
  if (sample.disk_usable)
  {
    lines.push_back({Format("Storage cache: %.1f / %.1f GB (this game %llu MB)",
                            sample.total_disk_bytes / GIB, sample.max_disk_bytes / GIB,
                            mib(sample.disk_cached_bytes))});
  }
  else
  {
    lines.push_back({"Storage cache: unavailable", true});
  }
  return lines;
}
}  // namespace RomM
