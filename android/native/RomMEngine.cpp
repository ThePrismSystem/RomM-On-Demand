// SPDX-License-Identifier: GPL-2.0-or-later

#include "RomMEngine.h"
#include "RomMFrameTimer.h"

#include <array>
#include <atomic>
#include <charconv>
#include <mutex>
#include <shared_mutex>
#include <unordered_set>
#include <utility>

#ifdef __ANDROID__
#include <android/log.h>
#define ROMM_LOG_ERROR(...) __android_log_print(ANDROID_LOG_ERROR, "RomM", __VA_ARGS__)
#else
#include <cstdio>
#define ROMM_LOG_ERROR(...) (std::fprintf(stderr, __VA_ARGS__), std::fputc('\n', stderr))
#endif

namespace RomM
{
namespace
{
constexpr std::string_view PATH_PREFIX = "romm://";
constexpr std::chrono::milliseconds STATS_POLL_INTERVAL{500};

std::atomic<romm_engine_t*> s_engine = nullptr;

std::shared_mutex s_files_mutex;
std::unordered_map<std::uint64_t, KnownFile> s_files;

std::mutex s_opened_mutex;
std::unordered_set<std::uint64_t> s_opened;

// The game being played, for the streaming stats panel; 0 before any RomM game boots.
std::atomic<std::uint64_t> s_played_file = 0;
StreamStats s_stats;
Launch s_launch;
Wait s_wait;

std::mutex s_open_mutex;
std::unordered_set<OpenFile*> s_open;

std::atomic<bool> s_recording = false;
std::mutex s_frames_mutex;
FrameTimer s_frames;

std::optional<FileSample> PollFile(romm_engine_t* engine, std::uint64_t file_id)
{
  std::optional<std::uint64_t> size;
  {
    std::shared_lock lock(s_files_mutex);
    const auto it = s_files.find(file_id);
    if (it != s_files.end())
      size = it->second.size;
  }
  if (!size)
    return std::nullopt;

  std::array<char, 2048> buffer{};
  std::size_t required = 0;
  if (romm_engine_file_stats(engine, file_id, buffer.data(), buffer.size(), &required) != ROMM_OK ||
      required == 0)
  {
    return std::nullopt;
  }
  return ParseFileSample(std::string_view(buffer.data(), required - 1), *size);
}

// Brings s_stats up to date, at most once per STATS_POLL_INTERVAL.
void PollStats(romm_engine_t* engine, std::uint64_t file_id, StreamStats::Clock::time_point now)
{
  static std::mutex s_poll_mutex;
  static StreamStats::Clock::time_point s_last_poll{};
  std::lock_guard lock(s_poll_mutex);
  if (now - s_last_poll < STATS_POLL_INTERVAL)
    return;
  s_last_poll = now;
  if (const std::optional<FileSample> sample = PollFile(engine, file_id))
    s_stats.Sampled(*sample, now);
}
}  // namespace

void InstallEngine(romm_engine_t* engine)
{
  s_engine.store(engine);
}

romm_engine_t* GetEngine()
{
  return s_engine.load();
}

void SetKnownFiles(std::unordered_map<std::uint64_t, KnownFile> files)
{
  std::unique_lock lock(s_files_mutex);
  s_files = std::move(files);
}

std::optional<std::uint64_t> ParseFileId(std::string_view path)
{
  if (path.substr(0, PATH_PREFIX.size()) != PATH_PREFIX)
    return std::nullopt;
  path.remove_prefix(PATH_PREFIX.size());
  const std::string_view digits = path.substr(0, path.find('/'));
  std::uint64_t id = 0;
  const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), id);
  if (digits.empty() || error != std::errc{} || end != digits.data() + digits.size())
    return std::nullopt;
  return id;
}

std::optional<std::uint64_t> KnownSize(std::string_view path)
{
  const std::optional<std::uint64_t> file_id = ParseFileId(path);
  if (!file_id)
    return std::nullopt;
  std::shared_lock lock(s_files_mutex);
  const auto it = s_files.find(*file_id);
  if (it == s_files.end() || it->second.path != path)
    return std::nullopt;
  return it->second.size;
}

void SetPlayedFile(std::uint64_t file_id)
{
  s_played_file.store(file_id);
  s_stats.Reset();
  s_launch.Begin();
  s_wait.Begin();
}

void EndGame()
{
  s_launch.End();
  s_wait.End();
}

void QuitGame()
{
  EndGame();
  std::lock_guard lock(s_open_mutex);
  for (OpenFile* const file : s_open)
    file->Close();
}

LaunchProgress LaunchNow()
{
  romm_engine_t* const engine = s_engine.load();
  const Launch::Clock::time_point now = Launch::Clock::now();
  LaunchProgress progress{s_launch.Now(now), 0, s_wait.Now(now)};
  if (engine && progress.state.loading)
  {
    PollStats(engine, s_played_file.load(), now);
    progress.bytes_per_second = s_stats.BytesPerSecond();
  }
  return progress;
}

romm_result_t StartTrace(const std::string& path)
{
  romm_engine_t* const engine = s_engine.load();
  if (!engine)
    return ROMM_ERROR_INVALID_STATE;
  const romm_result_t result = romm_engine_start_trace(engine, path.c_str());
  {
    std::lock_guard lock(s_frames_mutex);
    s_frames = {};
  }
  s_recording.store(result == ROMM_OK);
  return result;
}

void StopTrace()
{
  romm_engine_t* const engine = s_engine.load();
  if (s_recording.exchange(false) && engine)
    romm_engine_stop_trace(engine);
}

void FrameShown()
{
  if (s_launch.Active())
    s_launch.FrameShown(Launch::Clock::now());
  if (!s_recording.load(std::memory_order_relaxed))
    return;
  std::optional<FrameTimer::Clock::duration> slow;
  {
    std::lock_guard lock(s_frames_mutex);
    slow = s_frames.Shown(FrameTimer::Clock::now());
  }
  if (slow)
  {
    romm_engine_trace_frame(
        s_engine.load(),
        static_cast<std::uint64_t>(std::chrono::nanoseconds(*slow).count()));
  }
}

std::vector<std::uint64_t> TakeOpenedFileIds()
{
  std::unordered_set<std::uint64_t> opened;
  {
    std::lock_guard lock(s_opened_mutex);
    opened.swap(s_opened);
  }
  return {opened.begin(), opened.end()};
}

std::vector<Line> PanelLines()
{
  romm_engine_t* const engine = s_engine.load();
  const std::uint64_t file_id = s_played_file.load();
  if (!engine || !file_id)
    return {};

  const StreamStats::Clock::time_point now = StreamStats::Clock::now();
  PollStats(engine, file_id, now);
  std::vector<Line> lines = s_stats.Lines(now);
  if (!lines.empty() && s_recording.load())
    lines.push_back({"Recording streaming trace"});
  return lines;
}

std::unique_ptr<OpenFile> OpenFile::Open(std::string_view path)
{
  romm_engine_t* const engine = s_engine.load();
  const std::optional<std::uint64_t> file_id = ParseFileId(path);
  const std::optional<std::uint64_t> size = KnownSize(path);
  if (!engine || !file_id || !size)
    return nullptr;

  romm_handle_t handle = 0;
  const romm_result_t result = romm_engine_open_file(engine, *file_id, &handle);
  if (result != ROMM_OK)
  {
    ROMM_LOG_ERROR("Opening RomM file %llu failed: %s", static_cast<unsigned long long>(*file_id),
                   romm_result_string(result));
    return nullptr;
  }
  {
    std::lock_guard lock(s_opened_mutex);
    s_opened.insert(*file_id);
  }
  return std::unique_ptr<OpenFile>(new OpenFile(engine, handle, *file_id, *size));
}

OpenFile::OpenFile(romm_engine_t* engine, romm_handle_t handle, std::uint64_t file_id,
                   std::uint64_t size)
    : m_engine(engine), m_handle(handle), m_file_id(file_id), m_size(size)
{
  std::lock_guard lock(s_open_mutex);
  s_open.insert(this);
}

OpenFile::~OpenFile()
{
  {
    std::lock_guard lock(s_open_mutex);
    s_open.erase(this);
  }
  Close();
}

void OpenFile::Close()
{
  if (!m_closed.exchange(true))
    romm_engine_close_file(m_engine, m_handle);
}

std::size_t OpenFile::Read(std::uint64_t offset, std::uint8_t* out, std::size_t size)
{
  if (offset >= m_size)
    return 0;
  if (size > m_size - offset)
    size = static_cast<std::size_t>(m_size - offset);

  const bool timed = m_file_id == s_played_file.load(std::memory_order_relaxed);
  const StreamStats::Clock::time_point started = StreamStats::Clock::now();
  if (timed)
    s_stats.ReadStarted(started);
  Wait::Read waiting(s_wait, started);
  std::optional<std::uint64_t> launch_read;
  if (s_launch.Active())
    launch_read = s_launch.ReadStarted(started);

  // The engine may return fewer bytes than requested; keep asking until the request is filled.
  std::size_t done = 0;
  while (done < size)
  {
    std::size_t count = 0;
    const romm_result_t result =
        romm_engine_read_at(m_engine, m_handle, offset + done, out + done, size - done, &count);
    if (result != ROMM_OK && waiting.Again(result, m_readable.load()))
      continue;
    if (m_closed.load())
      break;
    if (result != ROMM_OK || count == 0)
    {
      ROMM_LOG_ERROR("RomM read of %zu bytes at %llu failed: %s", size - done,
                     static_cast<unsigned long long>(offset + done), romm_result_string(result));
      break;
    }
    m_readable.store(true);
    done += count;
  }

  if (timed)
    s_stats.ReadFinished(started, StreamStats::Clock::now());
  if (launch_read)
    s_launch.ReadFinished(*launch_read, m_file_id, offset, done, Launch::Clock::now());
  return done;
}
}  // namespace RomM
