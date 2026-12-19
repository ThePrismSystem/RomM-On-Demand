// SPDX-License-Identifier: GPL-2.0-or-later

#include <future>

#include <gtest/gtest.h>

#include "RomMWait.h"

using namespace std::chrono_literals;
using RomM::Wait;

namespace
{
const Wait::Clock::time_point START = Wait::Clock::time_point{} + 1h;
}

TEST(RomMWait, TriesAgainOnlyWhenTheErrorMayPass)
{
  Wait wait{0ms};
  wait.Begin();
  Wait::Read read(wait, START);
  EXPECT_TRUE(read.Again(ROMM_ERROR_NETWORK, false));
  EXPECT_TRUE(read.Again(ROMM_ERROR_NETWORK, true));
  EXPECT_TRUE(read.Again(ROMM_ERROR_CONTENT_UNAVAILABLE, true));
  EXPECT_TRUE(read.Again(ROMM_ERROR_PROTOCOL, true));
  EXPECT_FALSE(read.Again(ROMM_ERROR_CONTENT_UNAVAILABLE, false));
  EXPECT_FALSE(read.Again(ROMM_ERROR_PROTOCOL, false));
  for (const romm_result_t result : {ROMM_ERROR_AUTHENTICATION, ROMM_ERROR_REMOTE_CHANGED,
                                     ROMM_ERROR_CANCELLED, ROMM_ERROR_INVALID_HANDLE})
  {
    EXPECT_FALSE(read.Again(result, true)) << romm_result_string(result);
  }
}

TEST(RomMWait, OnlyTheReadsOfAGameWait)
{
  Wait wait{0ms};
  Wait::Read listing(wait, START);
  EXPECT_FALSE(listing.Again(ROMM_ERROR_NETWORK, true));
  wait.Begin();
  EXPECT_FALSE(listing.Again(ROMM_ERROR_NETWORK, true));
  EXPECT_EQ(wait.Now(START + 1min), Wait::State::None);
}

TEST(RomMWait, TheEndOfTheGameEndsItsWaits)
{
  Wait wait{1h};
  wait.Begin();
  std::promise<void> started;
  auto again = std::async(std::launch::async, [&] {
    Wait::Read read(wait, Wait::Clock::now());
    started.set_value();
    return read.Again(ROMM_ERROR_NETWORK, true);
  });
  started.get_future().wait();
  wait.End();
  EXPECT_FALSE(again.get());
}

TEST(RomMWait, ANewGameEndsTheWaitsOfTheLastOne)
{
  Wait wait{0ms};
  wait.Begin();
  Wait::Read read(wait, START);
  wait.Begin();
  EXPECT_FALSE(read.Again(ROMM_ERROR_NETWORK, true));
  EXPECT_EQ(wait.Now(START + 1min), Wait::State::None);
}

TEST(RomMWait, TellsALongWaitFromALostConnection)
{
  Wait wait{0ms};
  wait.Begin();
  {
    Wait::Read slow(wait, START);
    EXPECT_EQ(wait.Now(START + 2999ms), Wait::State::None);
    EXPECT_EQ(wait.Now(START + 3s), Wait::State::Slow);
    Wait::Read failing(wait, START + 1s);
    EXPECT_TRUE(failing.Again(ROMM_ERROR_NETWORK, true));
    EXPECT_EQ(wait.Now(START + 3s), Wait::State::Slow);
    EXPECT_EQ(wait.Now(START + 4s), Wait::State::Unreachable);
  }
  EXPECT_EQ(wait.Now(START + 1min), Wait::State::None);
}
