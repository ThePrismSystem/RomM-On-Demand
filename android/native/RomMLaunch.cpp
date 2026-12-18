// SPDX-License-Identifier: GPL-2.0-or-later

#include "RomMLaunch.h"

#include <algorithm>

namespace RomM
{
void Launch::Begin()
{
  std::lock_guard lock(m_mutex);
  m_reads.clear();
  m_pieces.clear();
  m_waited = {};
  m_last_wait_end.reset();
  m_first_frame.reset();
  m_active.store(true);
}

void Launch::End()
{
  std::lock_guard lock(m_mutex);
  m_active.store(false);
}

std::uint64_t Launch::ReadStarted(Clock::time_point at)
{
  std::lock_guard lock(m_mutex);
  m_reads.emplace(++m_next_ticket, at);
  return m_next_ticket;
}

void Launch::ReadFinished(std::uint64_t ticket, std::uint64_t file_id, std::uint64_t offset,
                          std::uint64_t size, Clock::time_point at)
{
  std::lock_guard lock(m_mutex);
  const auto read = m_reads.find(ticket);
  if (read == m_reads.end())
    return;
  const Clock::time_point started = read->second;
  m_reads.erase(read);
  if (!Active())
    return;

  if (at - started >= WAIT_THRESHOLD)
  {
    m_waited += WaitedSince(started, at);
    m_last_wait_end = m_last_wait_end ? std::max(*m_last_wait_end, at) : at;
  }
  if (size > 0)
  {
    for (std::uint64_t piece = offset / PIECE; piece <= (offset + size - 1) / PIECE; ++piece)
      m_pieces.emplace(file_id, piece);
  }
}

void Launch::FrameShown(Clock::time_point at)
{
  std::lock_guard lock(m_mutex);
  if (!m_first_frame)
    m_first_frame = at;
}

Launch::State Launch::Now(Clock::time_point at)
{
  std::lock_guard lock(m_mutex);
  State state{Active(), m_pieces.size() * PIECE, m_waited};
  if (!state.loading)
    return state;

  const bool waiting = !m_reads.empty() && at - m_reads.begin()->second >= WAIT_THRESHOLD;
  if (waiting)
    state.waited += WaitedSince(m_reads.begin()->second, at);

  if (m_first_frame)
  {
    const Clock::time_point quiet_since =
        m_last_wait_end ? std::max(*m_first_frame, *m_last_wait_end) : *m_first_frame;
    if ((!waiting && at - quiet_since >= SETTLED) ||
        at - *m_first_frame >= LONGEST_AFTER_FIRST_FRAME)
    {
      state.loading = false;
      m_active.store(false);
    }
  }
  return state;
}

// The part of a wait that no earlier one has covered.
Launch::Clock::duration Launch::WaitedSince(Clock::time_point started, Clock::time_point at) const
{
  if (m_last_wait_end)
    started = std::max(started, *m_last_wait_end);
  return std::max(Clock::duration{}, at - started);
}
}  // namespace RomM
