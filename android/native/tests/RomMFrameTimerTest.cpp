// SPDX-License-Identifier: GPL-2.0-or-later

#include <gtest/gtest.h>

#include "RomMFrameTimer.h"

using namespace std::chrono_literals;

namespace
{
struct Frames
{
  // Shows `count` frames, each `interval` after the one before; returns how many were slow.
  int Show(int count, std::chrono::microseconds interval)
  {
    int slow = 0;
    for (int i = 0; i < count; ++i)
      slow += timer.Shown(now += interval).has_value();
    return slow;
  }
  RomM::FrameTimer timer;
  RomM::FrameTimer::Clock::time_point now{1h};
};
}  // namespace

TEST(RomMFrameTimer, ReportsAFrameThatTookLongerThanUsual)
{
  Frames f;
  EXPECT_EQ(f.Show(120, 16667us), 0);
  EXPECT_EQ(f.timer.Shown(f.now += 50ms), 50ms);
  EXPECT_EQ(f.Show(120, 16667us), 0);
}

TEST(RomMFrameTimer, LearnsTheGamesOwnFrameRate)
{
  Frames f;
  EXPECT_EQ(f.Show(120, 33333us), 0);
  EXPECT_FALSE(f.timer.Shown(f.now += 40ms));
  EXPECT_TRUE(f.timer.Shown(f.now += 66ms));
}

TEST(RomMFrameTimer, GetsUsedToALowerFrameRate)
{
  Frames f;
  f.Show(120, 16667us);
  EXPECT_LE(f.Show(120, 33333us), 10);
  EXPECT_EQ(f.Show(120, 33333us), 0);
}

TEST(RomMFrameTimer, IgnoresSmallDelaysAtAHighFrameRate)
{
  Frames f;
  f.Show(120, 8333us);
  EXPECT_FALSE(f.timer.Shown(f.now += 20ms));
}

TEST(RomMFrameTimer, OneLongPauseDoesNotHideTheNextSlowFrame)
{
  Frames f;
  f.Show(120, 16667us);
  EXPECT_TRUE(f.timer.Shown(f.now += 10s));
  EXPECT_TRUE(f.timer.Shown(f.now += 60ms));
}
