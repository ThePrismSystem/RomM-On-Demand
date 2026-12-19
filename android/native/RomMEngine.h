// SPDX-License-Identifier: GPL-2.0-or-later

// Serves "romm://<file id>/<file name>" paths to an emulator's file layer, reading them with a
// RomM-On-Demand engine. No JNI here, so it can be tested on a desktop build.

#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <romm/romm.h>

#include "RomMLaunch.h"
#include "RomMStreamStats.h"
#include "RomMWait.h"

namespace RomM
{
// The engine must outlive every read, so it is kept for the rest of the process.
void InstallEngine(romm_engine_t* engine);
romm_engine_t* GetEngine();

struct KnownFile
{
  std::string path;  // exactly as the game list uses it: "romm://<file id>/<file name>"
  std::uint64_t size;
};

// The catalog files that may be opened, keyed by catalog file id. Any other "romm://" path
// doesn't exist as far as the emulator is concerned.
void SetKnownFiles(std::unordered_map<std::uint64_t, KnownFile> files);

std::optional<std::uint64_t> ParseFileId(std::string_view path);

// The size of the file at exactly this path, if it is one of the known catalog files.
std::optional<std::uint64_t> KnownSize(std::string_view path);

// The catalog file of the game that is booting. The streaming stats panel shows this file. The panel
// and the launch's progress start afresh with each call. From here until the game ends, reads wait
// for a server that can't be reached.
void SetPlayedFile(std::uint64_t file_id);

// The game has stopped.
void EndGame();
// The player quits: ends every read that waits, and fails those that follow. An emulator can't
// shut down while one of its threads waits. Call it before that, from any thread.
void QuitGame();

// How far the booting game has loaded, the download speed in bytes per second, and whether the game
// waits for its data, also after the launch.
struct LaunchProgress
{
  Launch::State state;
  double bytes_per_second = 0;
  Wait::State wait = Wait::State::None;
};
LaunchProgress LaunchNow();

// Records the reads, downloads and slow frames to a file until StopTrace.
romm_result_t StartTrace(const std::string& path);
void StopTrace();

// The host calls this once per frame of the game. It costs next to nothing once the game has
// loaded, unless the session is being recorded.
void FrameShown();

// The ids of catalog files opened since the last call, for game-list scan progress.
std::vector<std::uint64_t> TakeOpenedFileIds();

// The streaming stats panel for the game being played; empty when no RomM game is playing.
std::vector<Line> PanelLines();

// A known catalog file opened for reading.
class OpenFile
{
public:
  static std::unique_ptr<OpenFile> Open(std::string_view path);

  ~OpenFile();
  OpenFile(const OpenFile&) = delete;
  OpenFile& operator=(const OpenFile&) = delete;

  std::uint64_t Size() const { return m_size; }

  // Reads up to `size` bytes at `offset`, fewer at the end of the file or after an error.
  std::size_t Read(std::uint64_t offset, std::uint8_t* out, std::size_t size);

private:
  OpenFile(romm_engine_t* engine, romm_handle_t handle, std::uint64_t file_id, std::uint64_t size);

  romm_engine_t* const m_engine;
  const romm_handle_t m_handle;
  const std::uint64_t m_file_id;
  const std::uint64_t m_size;
  std::atomic<bool> m_readable{false};  // a read has worked before
  std::atomic<bool> m_closed{false};

  void Close();
  friend void QuitGame();
};
}  // namespace RomM
