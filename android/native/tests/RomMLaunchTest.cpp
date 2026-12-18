// SPDX-License-Identifier: GPL-2.0-or-later

#include <gtest/gtest.h>

#include "RomMLaunch.h"

using namespace std::chrono_literals;

namespace
{
constexpr std::uint64_t MIB = 1 << 20;

class RomMLaunch : public ::testing::Test
{
protected:
  RomMLaunch() { launch.Begin(); }

  void Read(std::uint64_t file, std::uint64_t offset, std::uint64_t size, RomM::Launch::Clock::duration took)
  {
    const auto ticket = launch.ReadStarted(now);
    launch.ReadFinished(ticket, file, offset, size, now += took);
  }

  RomM::Launch launch;
  RomM::Launch::Clock::time_point now{1h};
};
}  // namespace

TEST_F(RomMLaunch, IsNotLoadingBeforeItBegins)
{
  RomM::Launch idle;
  EXPECT_FALSE(idle.Active());
  EXPECT_FALSE(idle.Now(now).loading);
}

TEST_F(RomMLaunch, CountsEachPieceOfEachFileOnce)
{
  Read(7, 0, 100, 1ms);
  Read(7, 5000, 100, 1ms);
  EXPECT_EQ(launch.Now(now).loaded_bytes, MIB);
  Read(7, MIB - 1, 2, 1ms);
  EXPECT_EQ(launch.Now(now).loaded_bytes, 2 * MIB);
  Read(8, 0, 3 * MIB, 1ms);
  EXPECT_EQ(launch.Now(now).loaded_bytes, 5 * MIB);
}

TEST_F(RomMLaunch, IgnoresEmptyReads)
{
  Read(7, 0, 0, 1ms);
  EXPECT_EQ(launch.Now(now).loaded_bytes, 0u);
}

TEST_F(RomMLaunch, AddsUpOnlyRealWaits)
{
  Read(7, 0, 1, 19ms);
  EXPECT_EQ(launch.Now(now).waited, 0ms);
  Read(7, MIB, 1, 300ms);
  Read(7, 2 * MIB, 1, 200ms);
  EXPECT_EQ(launch.Now(now).waited, 500ms);
}

TEST_F(RomMLaunch, CountsTheWaitThatIsStillGoingOn)
{
  launch.ReadStarted(now);
  EXPECT_EQ(launch.Now(now + 10ms).waited, 0ms);
  EXPECT_EQ(launch.Now(now + 1500ms).waited, 1500ms);
}

TEST_F(RomMLaunch, CountsOverlappingWaitsOnce)
{
  const auto a = launch.ReadStarted(now);
  const auto b = launch.ReadStarted(now + 100ms);
  launch.ReadFinished(a, 7, 0, 1, now + 300ms);
  EXPECT_EQ(launch.Now(now + 350ms).waited, 350ms);
  launch.ReadFinished(b, 7, MIB, 1, now + 400ms);
  EXPECT_EQ(launch.Now(now + 1s).waited, 400ms);
}

TEST_F(RomMLaunch, LoadsUntilTheGameHasShownFramesAndStoppedWaiting)
{
  Read(7, 0, 1, 1s);
  EXPECT_TRUE(launch.Now(now + 1min).loading) << "no frame yet";
  launch.FrameShown(now);
  EXPECT_TRUE(launch.Now(now + 2900ms).loading);
  EXPECT_FALSE(launch.Now(now + 3s).loading);
  EXPECT_FALSE(launch.Active());
}

TEST_F(RomMLaunch, KeepsLoadingWhileReadsStillWait)
{
  launch.FrameShown(now);
  now += 2s;
  Read(7, 0, 1, 2s);
  EXPECT_TRUE(launch.Now(now + 2900ms).loading);
  const auto open = launch.ReadStarted(now + 2900ms);
  EXPECT_TRUE(launch.Now(now + 6s).loading);
  launch.ReadFinished(open, 7, MIB, 1, now + 6s);
  EXPECT_FALSE(launch.Now(now + 9s).loading);
}

TEST_F(RomMLaunch, QuickReadsDontKeepItLoading)
{
  launch.FrameShown(now);
  for (int i = 0; i < 40; ++i)
  {
    Read(7, i * MIB, 1, 1ms);
    now += 100ms;
  }
  EXPECT_FALSE(launch.Now(now).loading);
}

TEST_F(RomMLaunch, EndsForAGameThatNeverStopsWaiting)
{
  launch.FrameShown(now);
  const auto first_frame = now;
  while (now < first_frame + 89s)
  {
    Read(7, 0, 1, 500ms);
    EXPECT_TRUE(launch.Now(now).loading);
  }
  launch.ReadStarted(now);
  EXPECT_FALSE(launch.Now(first_frame + 90s).loading);
}

TEST_F(RomMLaunch, KeepsItsTotalsOnceOver)
{
  Read(7, 0, 4 * MIB, 1s);
  launch.FrameShown(now);
  ASSERT_FALSE(launch.Now(now + 3s).loading);
  Read(7, 50 * MIB, 4 * MIB, 1s);
  EXPECT_EQ(launch.Now(now).loaded_bytes, 4 * MIB);
  EXPECT_EQ(launch.Now(now).waited, 1s);
}

TEST_F(RomMLaunch, ForgetsTheLastLaunchAndItsOpenReads)
{
  Read(7, 0, 4 * MIB, 1s);
  const auto open = launch.ReadStarted(now);
  launch.FrameShown(now);
  launch.Begin();
  launch.ReadFinished(open, 7, 0, MIB, now + 1s);
  const auto state = launch.Now(now + 1min);
  EXPECT_TRUE(state.loading);
  EXPECT_EQ(state.loaded_bytes, 0u);
  EXPECT_EQ(state.waited, 0ms);
}

TEST_F(RomMLaunch, CanBeEndedEarly)
{
  launch.End();
  EXPECT_FALSE(launch.Active());
  EXPECT_FALSE(launch.Now(now).loading);
}
