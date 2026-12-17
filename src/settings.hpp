#ifndef ROMM_SETTINGS_HPP
#define ROMM_SETTINGS_HPP

#include <cstddef>
#include <filesystem>
#include <nlohmann/json.hpp>

namespace romm {

using Settings = nlohmann::json;

Settings default_settings();
Settings normalize_settings(const Settings& values);
// cache.block_size_mib in bytes. It can be a fraction, in steps of 64 KiB, so that small reads
// (such as a disc header) don't download a whole mebibyte.
std::size_t block_size_bytes(const Settings& settings);

class SettingsStore {
  public:
    explicit SettingsStore(std::filesystem::path path);

    Settings load() const;
    Settings save(const Settings& values) const;

  private:
    std::filesystem::path path_;
};

} // namespace romm

#endif
