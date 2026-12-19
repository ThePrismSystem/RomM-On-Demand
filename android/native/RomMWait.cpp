// SPDX-License-Identifier: GPL-2.0-or-later

#include "RomMWait.h"

namespace RomM
{
void Wait::Begin()
{
  {
    std::lock_guard lock(m_mutex);
    m_reads.clear();
    m_game.store(++m_games);
  }
  m_ended.notify_all();
}

void Wait::End()
{
  {
    std::lock_guard lock(m_mutex);
    m_reads.clear();
    m_game.store(0);
  }
  m_ended.notify_all();
}

Wait::State Wait::Now(Clock::time_point at)
{
  std::lock_guard lock(m_mutex);
  State state = State::None;
  for (const auto& [ticket, read] : m_reads)
  {
    if (at - read.started < SHOWN_AFTER)
      break;
    if (read.failed)
      return State::Unreachable;
    state = State::Slow;
  }
  return state;
}

Wait::Read::Read(Wait& wait, Clock::time_point at) : m_wait(wait)
{
  if (!wait.m_game.load(std::memory_order_relaxed))
    return;
  std::lock_guard lock(wait.m_mutex);
  m_game = wait.m_game.load();
  if (!m_game)
    return;
  m_ticket = ++wait.m_next_ticket;
  wait.m_reads.emplace(m_ticket, Open{at});
}

Wait::Read::~Read()
{
  if (!m_game)
    return;
  std::lock_guard lock(m_wait.m_mutex);
  m_wait.m_reads.erase(m_ticket);
}

bool Wait::Read::Again(romm_result_t result, bool readable)
{
  const bool may_pass =
      result == ROMM_ERROR_NETWORK ||
      (readable && (result == ROMM_ERROR_CONTENT_UNAVAILABLE || result == ROMM_ERROR_PROTOCOL));
  if (!m_game || !may_pass)
    return false;
  std::unique_lock lock(m_wait.m_mutex);
  if (const auto read = m_wait.m_reads.find(m_ticket); read != m_wait.m_reads.end())
    read->second.failed = true;
  return !m_wait.m_ended.wait_for(lock, m_wait.m_pause,
                                  [this] { return m_wait.m_game.load() != m_game; });
}
}  // namespace RomM
