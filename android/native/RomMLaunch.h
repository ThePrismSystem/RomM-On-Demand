// SPDX-License-Identifier: GPL-2.0-or-later

// Follows a game from its start until it has loaded: how much it has read so far and how long it
// had to wait. No JNI or engine calls, so it can be tested anywhere.

#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <utility>

namespace RomM
{
class Launch
{
public:
  using Clock = std::chrono::steady_clock;

  // A quicker read came from RAM.
  static constexpr std::chrono::milliseconds WAIT_THRESHOLD{20};
  // The game has loaded when it shows frames and hasn't waited for this long.
  static constexpr std::chrono::seconds SETTLED{3};
  // Some games stream all the time; by then they are being played.
  static constexpr std::chrono::seconds LONGEST_AFTER_FIRST_FRAME{90};
  static constexpr std::uint64_t PIECE = 1024 * 1024;

  struct State
  {
    bool loading = false;
    std::uint64_t loaded_bytes = 0;  // in whole pieces, each counted once
    Clock::duration waited{};
  };

  void Begin();
  void End();
  bool Active() const { return m_active.load(std::memory_order_relaxed); }

  // Reads may come from several threads. ReadStarted's result goes to the matching ReadFinished.
  std::uint64_t ReadStarted(Clock::time_point at);
  void ReadFinished(std::uint64_t ticket, std::uint64_t file_id, std::uint64_t offset,
                    std::uint64_t size, Clock::time_point at);
  void FrameShown(Clock::time_point at);

  // Also notices that the game has loaded, which ends the launch.
  State Now(Clock::time_point at);

private:
  Clock::duration WaitedSince(Clock::time_point started, Clock::time_point at) const;

  std::atomic<bool> m_active{false};
  std::mutex m_mutex;
  std::uint64_t m_next_ticket = 0;
  std::map<std::uint64_t, Clock::time_point> m_reads;  // open ones, the earliest first
  std::set<std::pair<std::uint64_t, std::uint64_t>> m_pieces;
  Clock::duration m_waited{};
  std::optional<Clock::time_point> m_last_wait_end;
  std::optional<Clock::time_point> m_first_frame;
};
}  // namespace RomM
