// Fuzzes the launch order file that the engine reads when a game starts: what it loads must come
// back the same after a save.
#include "launch.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <unistd.h>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const auto folder = std::filesystem::temp_directory_path();
    const auto pid = std::to_string(::getpid());
    const auto input = folder / ("romm-fuzz-launch-" + pid + ".json");
    const auto saved = folder / ("romm-fuzz-launch-" + pid + "-saved.json");
    {
        std::ofstream out(input, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(size));
    }
    const auto first = romm::LaunchOrder::load(input);
    romm::LaunchOrder::save(saved, first);
    const auto second = romm::LaunchOrder::load(saved);
    if (first.files != second.files || first.order != second.order)
        __builtin_trap();
    std::error_code ignored;
    std::filesystem::remove(input, ignored);
    std::filesystem::remove(saved, ignored);
    return 0;
}
