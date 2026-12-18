#pragma once

#include <cstdint>
#include <stdexcept>

namespace romm {

// Reserve a distinct namespace for firmware while keeping generated
// identifiers within the exact integer range of JSON number consumers.
inline constexpr std::uint64_t firmware_id_base = 1ULL << 52;

inline constexpr bool is_firmware_file_id(std::uint64_t id) noexcept {
    return id >= firmware_id_base && id < firmware_id_base * 2;
}

inline std::uint64_t firmware_file_id(std::uint64_t remote_id) {
    if (remote_id == 0 || remote_id >= firmware_id_base)
        throw std::invalid_argument("Invalid firmware identifier");
    return firmware_id_base + remote_id;
}

inline std::uint64_t firmware_remote_id(std::uint64_t id) {
    if (!is_firmware_file_id(id) || id == firmware_id_base)
        throw std::invalid_argument("Invalid firmware content identifier");
    return id - firmware_id_base;
}

} // namespace romm
