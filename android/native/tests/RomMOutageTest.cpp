// SPDX-License-Identifier: GPL-2.0-or-later
// A game's reads while its server is away, with a real engine and a server on a loopback port.

#include <filesystem>
#include <future>
#include <random>

#include <gtest/gtest.h>

#include "RomMEngine.h"
#include "fake_romm.hpp"

using namespace std::chrono_literals;

namespace
{
constexpr std::uint64_t GAME = 101;
constexpr std::uint64_t FAR = 1 << 20;  // nothing near the start of the file downloads it

class RomMOutage : public testing::Test
{
protected:
  void SetUp() override
  {
    std::random_device random;
    m_root = std::filesystem::temp_directory_path() /
             ("romm-outage-" + std::to_string(random()) + "-" + std::to_string(random()));
    std::filesystem::create_directories(m_root);
    ASSERT_EQ(romm_engine_create(m_root.c_str(), nullptr, &m_engine), ROMM_OK);
    ASSERT_EQ(romm_engine_set_settings(m_engine, R"({"cache": {"retry_delay": 0.01,
                  "block_size_mib": 0.0625, "read_ahead": {"enabled": false}}})"),
              ROMM_OK);
    ASSERT_EQ(romm_engine_configure_session(m_engine, server.address().c_str(), "u", "p", 1),
              ROMM_OK);
    ASSERT_EQ(romm_engine_connect(m_engine, 1), ROMM_OK);
    RomM::InstallEngine(m_engine);
    RomM::SetKnownFiles({{GAME, {"romm://101/Game1.iso", FakeRomM::file_size}}});
    m_file = RomM::OpenFile::Open("romm://101/Game1.iso");
    ASSERT_TRUE(m_file);
  }

  void TearDown() override
  {
    server.away = server.missing = server.hold_content = false;
    RomM::QuitGame();
    m_file.reset();
    RomM::SetKnownFiles({});
    RomM::InstallEngine(nullptr);
    romm_engine_destroy(m_engine);
    std::error_code ignored;
    std::filesystem::remove_all(m_root, ignored);
  }

  // Whether the byte at `offset` arrived.
  bool Read(std::uint64_t offset)
  {
    std::uint8_t byte = 0;
    return m_file->Read(offset, &byte, 1) == 1 && byte == FakeRomM::at(offset);
  }

  std::future<bool> ReadAsync(std::uint64_t offset)
  {
    return std::async(std::launch::async, [this, offset] { return Read(offset); });
  }

  FakeRomM server;

private:
  std::filesystem::path m_root;
  romm_engine_t* m_engine = nullptr;
  std::unique_ptr<RomM::OpenFile> m_file;
};
}  // namespace

TEST_F(RomMOutage, TheGameWaitsUntilTheServerIsBack)
{
  RomM::SetPlayedFile(GAME);
  ASSERT_TRUE(Read(0));
  server.away = true;
  auto read = ReadAsync(FAR);
  EXPECT_EQ(read.wait_for(1500ms), std::future_status::timeout);
  server.away = false;
  ASSERT_EQ(read.wait_for(20s), std::future_status::ready);
  EXPECT_TRUE(read.get());
}

TEST_F(RomMOutage, TheGameWaitsForRomMBehindAProxy)
{
  RomM::SetPlayedFile(GAME);
  ASSERT_TRUE(Read(0));
  server.missing = true;
  auto read = ReadAsync(FAR);
  EXPECT_EQ(read.wait_for(500ms), std::future_status::timeout);
  server.missing = false;
  ASSERT_EQ(read.wait_for(20s), std::future_status::ready);
  EXPECT_TRUE(read.get());
}

TEST_F(RomMOutage, AFileTheServerNeverHadIsAnError)
{
  RomM::SetPlayedFile(GAME);
  server.missing = true;
  EXPECT_FALSE(Read(0));
}

TEST_F(RomMOutage, OutsideAGameAnOutageIsAnError)
{
  ASSERT_TRUE(Read(0));
  server.away = true;
  EXPECT_FALSE(Read(FAR));
}

TEST_F(RomMOutage, QuittingEndsAReadThatIsTriedAgain)
{
  RomM::SetPlayedFile(GAME);
  server.away = true;
  auto read = ReadAsync(FAR);
  EXPECT_EQ(read.wait_for(300ms), std::future_status::timeout);
  RomM::QuitGame();
  ASSERT_EQ(read.wait_for(5s), std::future_status::ready);
  EXPECT_FALSE(read.get());
}

TEST_F(RomMOutage, QuittingEndsAReadWithoutAnAnswer)
{
  RomM::SetPlayedFile(GAME);
  server.hold_content = true;
  auto read = ReadAsync(FAR);
  while (!server.held)
    std::this_thread::sleep_for(1ms);
  RomM::QuitGame();
  ASSERT_EQ(read.wait_for(5s), std::future_status::ready);
  EXPECT_FALSE(read.get());
  // Further reads of the emulator that is shutting down don't wait either.
  EXPECT_FALSE(Read(0));
}
