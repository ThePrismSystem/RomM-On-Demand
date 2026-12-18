// SPDX-License-Identifier: GPL-2.0-or-later

#include "RomMStreamStats.h"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <map>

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

// Reads the top-level numbers and booleans of a JSON object; nested values are skipped.
class FlatJson
{
public:
  explicit FlatJson(std::string_view text) : m_text(text) {}

  bool Parse()
  {
    SkipSpace();
    if (!Take('{'))
      return false;
    SkipSpace();
    if (!Take('}'))
    {
      do
      {
        SkipSpace();
        std::string key;
        if (!String(&key))
          return false;
        SkipSpace();
        if (!Take(':'))
          return false;
        SkipSpace();
        if (!Member(key))
          return false;
        SkipSpace();
      } while (Take(','));
      if (!Take('}'))
        return false;
    }
    SkipSpace();
    return m_pos == m_text.size();
  }

  std::uint64_t Number(const std::string& key) const
  {
    const auto it = m_numbers.find(key);
    return it == m_numbers.end() || it->second < 0 ? 0 : static_cast<std::uint64_t>(it->second);
  }

  bool Bool(const std::string& key) const
  {
    const auto it = m_bools.find(key);
    return it != m_bools.end() && it->second;
  }

private:
  bool Member(const std::string& key)
  {
    if (Word("true"))
      return m_bools[key] = true, true;
    if (Word("false"))
      return m_bools[key] = false, true;
    if (m_pos < m_text.size() && (m_text[m_pos] == '-' || (m_text[m_pos] >= '0' && m_text[m_pos] <= '9')))
    {
      const std::string number(m_text.substr(m_pos, m_text.find_first_of(",}] \t\r\n", m_pos) - m_pos));
      char* end = nullptr;
      const double value = std::strtod(number.c_str(), &end);
      if (end != number.c_str() + number.size())
        return false;
      m_numbers[key] = value;
      m_pos += number.size();
      return true;
    }
    return Skip(0);
  }

  // Skips any JSON value.
  bool Skip(int depth)
  {
    if (depth > 32 || m_pos >= m_text.size())
      return false;
    const char c = m_text[m_pos];
    if (c == '"')
      return String(nullptr);
    if (c == '{' || c == '[')
    {
      const char close = c == '{' ? '}' : ']';
      ++m_pos;
      SkipSpace();
      if (Take(close))
        return true;
      do
      {
        SkipSpace();
        if (c == '{')
        {
          if (!String(nullptr))
            return false;
          SkipSpace();
          if (!Take(':'))
            return false;
          SkipSpace();
        }
        if (!Skip(depth + 1))
          return false;
        SkipSpace();
      } while (Take(','));
      return Take(close);
    }
    if (Word("true") || Word("false") || Word("null"))
      return true;
    const std::size_t end = m_text.find_first_of(",}] \t\r\n", m_pos);
    if (end == m_pos)
      return false;
    m_pos = end == std::string_view::npos ? m_text.size() : end;
    return true;
  }

  bool String(std::string* out)
  {
    if (!Take('"'))
      return false;
    while (m_pos < m_text.size())
    {
      const char c = m_text[m_pos++];
      if (c == '"')
        return true;
      if (c == '\\')
      {
        if (m_pos >= m_text.size())
          return false;
        ++m_pos;
        continue;
      }
      if (out)
        out->push_back(c);
    }
    return false;
  }

  bool Word(std::string_view word)
  {
    if (m_text.substr(m_pos, word.size()) != word)
      return false;
    m_pos += word.size();
    return true;
  }

  bool Take(char c)
  {
    if (m_pos >= m_text.size() || m_text[m_pos] != c)
      return false;
    ++m_pos;
    return true;
  }

  void SkipSpace()
  {
    while (m_pos < m_text.size() && (m_text[m_pos] == ' ' || m_text[m_pos] == '\t' ||
                                     m_text[m_pos] == '\r' || m_text[m_pos] == '\n'))
    {
      ++m_pos;
    }
  }

  std::string_view m_text;
  std::size_t m_pos = 0;
  std::map<std::string, double> m_numbers;
  std::map<std::string, bool> m_bools;
};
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
  FlatJson stats(json);
  if (!stats.Parse())
    return std::nullopt;

  FileSample sample;
  sample.file_size = file_size;
  sample.cached_bytes = stats.Number("cached_bytes");
  sample.downloading = stats.Bool("downloading");
  sample.http_requests = stats.Number("http_requests");
  sample.http_time_ms = stats.Number("http_time_ms");
  sample.http_errors = stats.Number("http_errors");
  sample.total_cached_bytes = stats.Number("total_cached_bytes");
  sample.max_cached_bytes = stats.Number("max_cached_bytes");
  sample.total_downloaded_bytes = stats.Number("total_downloaded_bytes");
  sample.disk_cached_bytes = stats.Number("disk_cached_bytes");
  sample.total_disk_bytes = stats.Number("total_disk_bytes");
  sample.max_disk_bytes = stats.Number("max_disk_bytes");
  sample.disk_usable = stats.Bool("disk_usable");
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
