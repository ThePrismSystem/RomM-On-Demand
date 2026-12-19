#pragma once
#include <cstdint>
#include <fstream>
#include <istream>
#include <limits>
#include <optional>
#include <string>
namespace romm {
// The bytes apps can still use before the system runs short, from the contents of /proc/meminfo.
// Unlike free memory plus file cache, this leaves out shared memory, which can't be dropped and is
// where an emulator may keep the console's RAM.
inline std::optional<std::uint64_t> available_memory(std::istream& meminfo) {
    std::string name;
    std::uint64_t kilobytes = 0;
    while (meminfo >> name >> kilobytes) {
        if (name == "MemAvailable:")
            return kilobytes * 1024;
        meminfo.ignore(std::numeric_limits<std::streamsize>::max(), '\n');
    }
    return std::nullopt;
}
// Nothing on systems without /proc/meminfo.
inline std::optional<std::uint64_t> available_memory() {
    std::ifstream meminfo("/proc/meminfo");
    return available_memory(meminfo);
}
} // namespace romm
