// SPDX-License-Identifier: GPL-2.0-or-later

#include <gtest/gtest.h>

#include "RomMEngine.h"

TEST(RomMEngine, ParsesOnlyRomMPaths)
{
  EXPECT_EQ(RomM::ParseFileId("romm://42/Game [0100000000010000].nsp"), 42u);
  EXPECT_EQ(RomM::ParseFileId("romm://7"), 7u);
  EXPECT_FALSE(RomM::ParseFileId("/storage/emulated/0/Game.nsp"));
  EXPECT_FALSE(RomM::ParseFileId("romm:///Game.nsp"));
  EXPECT_FALSE(RomM::ParseFileId("romm://12a/Game.nsp"));
  EXPECT_FALSE(RomM::ParseFileId("romm://-3/Game.nsp"));
  EXPECT_FALSE(RomM::ParseFileId("ROMM://1/Game.nsp"));
}

TEST(RomMEngine, KnowsOnlyTheListedPaths)
{
  std::unordered_map<std::uint64_t, RomM::KnownFile> files;
  files.emplace(5, RomM::KnownFile{"romm://5/Game.nsp", 1234});
  RomM::SetKnownFiles(std::move(files));

  EXPECT_EQ(RomM::KnownSize("romm://5/Game.nsp"), 1234u);
  EXPECT_FALSE(RomM::KnownSize("romm://5/Renamed.nsp"));
  EXPECT_FALSE(RomM::KnownSize("romm://6/Other.nsp"));
  RomM::SetKnownFiles({});
  EXPECT_FALSE(RomM::KnownSize("romm://5/Game.nsp"));
}

TEST(RomMEngine, OpensNothingWithoutAnEngine)
{
  std::unordered_map<std::uint64_t, RomM::KnownFile> files;
  files.emplace(5, RomM::KnownFile{"romm://5/Game.nsp", 1234});
  RomM::SetKnownFiles(std::move(files));
  EXPECT_EQ(RomM::OpenFile::Open("romm://5/Game.nsp"), nullptr);
  RomM::SetKnownFiles({});
}
