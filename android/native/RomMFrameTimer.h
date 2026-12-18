// SPDX-License-Identifier: GPL-2.0-or-later

// Finds the frames that took clearly longer than the ones before them.

#pragma once

#include <algorithm>
#include <chrono>
#include <optional>

namespace RomM
{
class FrameTimer
{
public:
  using Clock = std::chrono::steady_clock;

  // Call it once per frame. Returns the frame's duration if it was slow.
  std::optional<Clock::duration> Shown(Clock::time_point now)
  {
    const Clock::duration took = now - m_last;
    const bool first = m_last == Clock::time_point{};
    m_last = now;
    if (first)
      return std::nullopt;
    if (m_usual == Clock::duration{})
      m_usual = took;
    const bool slow = took > MINIMUM && took > m_usual * 3 / 2;
    // A long pause counts as one slow frame, so that it doesn't become the usual.
    m_usual += (std::min(took, m_usual * 2) - m_usual) / 16;
    return slow ? std::optional(took) : std::nullopt;
  }

private:
  static constexpr std::chrono::milliseconds MINIMUM{25};
  Clock::time_point m_last{};
  Clock::duration m_usual{};
};
}  // namespace RomM
