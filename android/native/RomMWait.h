// SPDX-License-Identifier: GPL-2.0-or-later

// Keeps a game waiting for its data while the server can't be reached. Most games never recover
// from a read error. No JNI or engine calls, so it can be tested anywhere.

#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <map>
#include <mutex>

#include <romm/romm.h>

namespace RomM
{
class Wait
{
public:
  using Clock = std::chrono::steady_clock;

  // Shorter waits aren't worth a message.
  static constexpr std::chrono::seconds SHOWN_AFTER{3};

  enum class State
  {
    None,
    Slow,         // a read takes long
    Unreachable,  // a read takes long and has failed at least once
  };

  explicit Wait(std::chrono::milliseconds pause = std::chrono::seconds{1}) : m_pause(pause) {}

  // A game starts. Only reads that start from here on are tried again.
  void Begin();
  // The game has stopped, or is about to: its waiting reads fail.
  void End();

  State Now(Clock::time_point at);

  // A read, from its first attempt to its last. Reads may come from several threads.
  class Read
  {
  public:
    Read(Wait& wait, Clock::time_point at);
    ~Read();
    Read(const Read&) = delete;
    Read& operator=(const Read&) = delete;

    // After a failed attempt: pauses, then says whether to try again. `readable` is whether the
    // file could be read before. If so, an answer without the file comes from something in the
    // server's place, such as a proxy or a captive portal.
    bool Again(romm_result_t result, bool readable);

  private:
    Wait& m_wait;
    std::uint64_t m_game = 0;  // 0 outside a game
    std::uint64_t m_ticket = 0;
  };

private:
  struct Open
  {
    Clock::time_point started;
    bool failed = false;
  };

  const std::chrono::milliseconds m_pause;
  std::atomic<std::uint64_t> m_game{0};  // counts games; 0 while none is running
  std::mutex m_mutex;
  std::condition_variable m_ended;
  std::uint64_t m_games = 0;
  std::uint64_t m_next_ticket = 0;
  std::map<std::uint64_t, Open> m_reads;
};
}  // namespace RomM
