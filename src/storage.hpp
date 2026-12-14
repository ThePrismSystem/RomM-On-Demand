#ifndef ROMM_STORAGE_HPP
#define ROMM_STORAGE_HPP

#include <filesystem>
#include <string_view>

namespace romm {

void recover_file_replacement(
    const std::filesystem::path& destination);

void replace_file(
    const std::filesystem::path& source,
    const std::filesystem::path& destination);

void atomic_write(
    const std::filesystem::path& destination,
    std::string_view data,
    bool require_private_permissions = true);

} // namespace romm

#endif
