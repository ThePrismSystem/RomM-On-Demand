#include "settings.hpp"
#include "storage.hpp"

#include <cmath>
#include <fstream>
#include <stdexcept>
#include <utility>

namespace romm {

Settings default_settings() {
    return Settings::parse(R"({
        "catalog": {
            "page_size": 100,
            "refresh_interval_seconds": 900
        },
        "cache": {
            "block_size_mib": 1.0,
            "max_size_mib": 2048,
            "memory_reserve_mib": 0.0,
            "disk": {
                "path": "",
                "max_size_mib": 4096
            },
            "initial_buffer_blocks": 8,
            "background_workers": 2,
            "foreground_slots": 1,
            "retry_attempts": 3,
            "retry_delay": 0.5,
            "timeout": [10, 60],
            "progressive": {
                "enabled": true,
                "minimum_file_size_mib": 32,
                "minimum_open_seconds": 0.5,
                "minimum_read_calls": 8,
                "minimum_unique_blocks": 2,
                "share_order_after_seconds": 150.0
            },
            "read_ahead": {
                "enabled": true,
                "maximum_blocks": 64,
                "maximum_cache_fraction": 0.25
            }
        },
        "filesystem": {
            "mount_point": "~/RomM_Library"
        }
    })");
}

namespace {

// Each is a thread or a connection; more than the HTTP client's 32 connections only wait.
constexpr double maximum_requests = 256;

bool finite_number(const Settings& value) {
    return value.is_number() && std::isfinite(value.get<double>());
}

Settings merge_settings(const Settings& defaults, const Settings& supplied) {
    if (!supplied.is_object())
        throw std::invalid_argument("Expected configuration object");

    auto result = defaults;

    for (auto it = supplied.begin(); it != supplied.end(); ++it) {

        const auto& key = it.key();
        const auto& value = it.value();

        if (!defaults.contains(key))
            throw std::invalid_argument("Unknown setting: " + key);

        const auto& original = defaults.at(key);

        if (original.is_object()) {
            result[key] = merge_settings(original, value);
            continue;
        }

        bool valid = false;

        if (original.is_boolean()) {
            valid = value.is_boolean();
        } else if (original.is_number_integer()) {
            valid = value.is_number_integer() && value.get<double>() > 0 &&
                    value.get<double>() <= 2147483647.0;
        } else if (original.is_number_float()) {
            valid = finite_number(value) && value.get<double>() >= 0;
        } else if (original.is_array()) {
            valid = value.is_array() && value.size() == 2;

            if (valid) {
                for (const auto& item : value) {
                    if (!finite_number(item) || item.get<double>() <= 0)
                        valid = false;
                }
            }
        } else if (original.is_string()) {
            if (value.is_string()) {
                const auto text = value.get<std::string>();

                // An empty value is allowed only where the default is empty (meaning "off").
                valid = text.empty() ? original.get<std::string>().empty()
                                     : text.find_first_not_of(" \t\r\n") != std::string::npos &&
                                           text.find('\0') == std::string::npos;
            }
        }

        if (!valid)
            throw std::invalid_argument("Invalid setting: " + key);

        result[key] = value;
    }

    return result;
}

} // namespace

Settings normalize_settings(const Settings& values) {
    if (!values.is_object())
        throw std::invalid_argument("Expected configuration object");

    auto supplied = values;

    supplied.erase("server");
    supplied.erase("username");
    supplied.erase("password");

    auto result = merge_settings(default_settings(), supplied);

    const auto& cache = result.at("cache");

    if (cache.at("max_size_mib").get<double>() < cache.at("block_size_mib").get<double>())
        throw std::invalid_argument("Invalid cache capacity");

    // Version 1.2.0 and older only read whole numbers of mebibytes, written without a fraction.
    if (block_size_bytes(result) % 1048576 == 0)
        result["cache"]["block_size_mib"] = block_size_bytes(result) / 1048576;

    for (const auto* key : {"background_workers", "foreground_slots"})
        if (cache.at(key).get<double>() > maximum_requests)
            throw std::invalid_argument("Too many parallel requests: " + std::string(key));

    const auto& disk = cache.at("disk");

    if (!disk.at("path").get<std::string>().empty() &&
        disk.at("max_size_mib").get<double>() < cache.at("block_size_mib").get<double>())
        throw std::invalid_argument("Invalid storage cache capacity");

    const auto fraction = cache.at("read_ahead").at("maximum_cache_fraction").get<double>();

    if (fraction <= 0 || fraction > 1)
        throw std::invalid_argument("Invalid read-ahead fraction");

    return result;
}

std::size_t block_size_bytes(const Settings& settings) {
    constexpr double step = 65536;
    const double steps = settings.at("cache").at("block_size_mib").get<double>() * 1048576 / step;
    if (!(steps >= 1 && steps <= 65536) || steps != std::floor(steps))
        throw std::invalid_argument("Block size must be a multiple of 64 KiB, up to 4 GiB");
    return static_cast<std::size_t>(steps) * static_cast<std::size_t>(step);
}

SettingsStore::SettingsStore(std::filesystem::path path) : path_(std::move(path)) {
    if (path_.empty())
        throw std::invalid_argument("Settings path required");
}

Settings SettingsStore::load() const {
    recover_file_replacement(path_);

    if (!std::filesystem::exists(path_))
        return normalize_settings(default_settings());

    std::ifstream stream(path_, std::ios::binary);

    if (!stream)
        throw std::runtime_error("Unable to open settings");

    return normalize_settings(Settings::parse(stream));
}

Settings SettingsStore::save(const Settings& values) const {
    const auto normalized = normalize_settings(values);

    // Version 1.2.0 and older refuse settings they don't know, so write these only when used.
    auto saved = normalized;
    if (saved["cache"]["disk"]["path"] == "")
        saved["cache"].erase("disk");
    if (saved["cache"]["memory_reserve_mib"] == 0)
        saved["cache"].erase("memory_reserve_mib");
    auto& progressive = saved["cache"]["progressive"];
    if (progressive["share_order_after_seconds"] ==
        default_settings()["cache"]["progressive"]["share_order_after_seconds"])
        progressive.erase("share_order_after_seconds");

    atomic_write(path_, saved.dump(4) + "\n", false);

    return normalized;
}

} // namespace romm
