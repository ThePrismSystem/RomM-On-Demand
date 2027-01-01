#include "catalog_sync.hpp"
#include "content_id.hpp"
#include <algorithm>
#include <map>
#ifdef ROMM_CRYPTO_MBEDTLS
#include <mbedtls/md.h>
#else
#include <openssl/evp.h>
#endif
#include <ctime>
#include <sstream>
#include <iomanip>
#include <optional>
namespace romm {
using Json = Catalog::Json;
std::string catalog_identity(const RomMApi& api) {
    auto input = api.server() + std::string(1, '\0') + api.username();
#ifdef ROMM_CRYPTO_MBEDTLS
    unsigned char digest[32];
    unsigned int length = sizeof(digest);
    const auto* info = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    if (!info || mbedtls_md(info, reinterpret_cast<const unsigned char*>(input.data()), input.size(), digest) != 0)
        throw std::runtime_error("Identity digest failed");
#else
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned int length = 0;
    if (EVP_Digest(input.data(), input.size(), digest, &length, EVP_sha256(), nullptr) != 1)
        throw std::runtime_error("Identity digest failed");
#endif
    std::ostringstream out;
    for (unsigned i = 0; i < length; ++i)
        out << std::hex << std::setw(2) << std::setfill('0') << unsigned(digest[i]);
    return out.str();
}
static Json optional(const Json& j, const char* key) {
    return j.contains(key) ? j.at(key) : Json(nullptr);
}
static bool flag(const Json& j, const char* key) {
    auto v = optional(j, key);
    return !v.is_null() && v.get<bool>();
}
static Json number(const Json& v) {
    if (!v.is_number_integer() || (!v.is_number_unsigned() && v.get<std::int64_t>() < 0))
        throw std::runtime_error("Invalid catalog integer");
    return v;
}
static std::string path_for(const Json& r, const Json& f) {
    auto path = f.at("full_path").get<std::string>();
    std::vector<std::string> parts;
    std::size_t start = 0;
    for (;;) {
        auto end = path.find('/', start);
        auto part = path.substr(start, end - start);
        if (part.empty() || part == "." || part == ".." || part.find('\0') != std::string::npos)
            throw std::runtime_error("Invalid remote path");
        parts.push_back(part);
        if (end == std::string::npos)
            break;
        start = end + 1;
    }
    if (parts.size() < 3 || parts[0] != "roms" || parts[1] != r.at("platform_fs_slug") ||
        parts.back() != f.at("file_name"))
        throw std::runtime_error("Remote path mismatch");
    return path.substr(4);
}
PlatformSelection select_platforms(const Json& platforms, const std::set<std::string>& wanted) {
    if (!platforms.is_array())
        throw std::runtime_error("Invalid platform list");
    PlatformSelection selection;
    for (const auto& p : platforms) {
        auto slug = optional(p, "slug");
        auto folder = optional(p, "fs_slug");
        bool matches = (slug.is_string() && wanted.count(slug.get<std::string>())) ||
                       (folder.is_string() && wanted.count(folder.get<std::string>()));
        if (!matches)
            continue;
        selection.ids.push_back(number(p.at("id")).get<std::uint64_t>());
        if (folder.is_string())
            selection.folders.insert(folder.get<std::string>());
    }
    return selection;
}
static bool supported_rom_file(const Json& file) {
    if (flag(file, "missing_from_fs"))
        return false;

    // RomM's categories for files that can be played or installed; the others are manuals,
    // patches, cheats and media.
    static const std::set<std::string> content = {"game", "update",      "dlc",       "hack", "mod",
                                                  "demo", "translation", "prototype"};
    const auto category = optional(file, "category");

    return category.is_null() ||
           (category.is_string() && content.count(category.get<std::string>()));
}

static bool safe_segment(const std::string& value) {
    return !value.empty() && value != "." && value != ".." &&
           value.find('/') == std::string::npos &&
           value.find('\\') == std::string::npos &&
           value.find('\0') == std::string::npos;
}

static std::string firmware_path(const std::string& platform,
                                 const std::string& filename,
                                 const std::string& full_path) {
    if (!safe_segment(platform) || !safe_segment(filename))
        throw std::runtime_error("Invalid firmware path segment");

    std::vector<std::string> parts;
    std::size_t start = 0;

    for (;;) {
        const auto end = full_path.find('/', start);
        const auto part = full_path.substr(start, end - start);

        if (!safe_segment(part))
            throw std::runtime_error("Invalid firmware remote path");

        parts.push_back(part);

        if (end == std::string::npos)
            break;

        start = end + 1;
    }

    if (parts.back() != filename)
        throw std::runtime_error("Firmware filename mismatch");

    std::size_t first = 0;

    if (parts.size() >= 3 &&
        (parts[0] == "bios" || parts[0] == "firmware") &&
        parts[1] == platform)
        first = 2;

    std::string result = "/.firmware/" + platform;

    for (auto i = first; i < parts.size(); ++i)
        result += "/" + parts[i];

    return result;
}

// The server's firmware, or nothing when it answers with an error or something other than a list.
// The games still sync then, and the stored firmware stays. A lost connection fails the whole sync,
// which leaves the stored catalog as it is.
static std::optional<Json> list_firmware(const RomMApi& api) {
    try {
        return api.get_firmware();
    } catch (const HttpStatusError&) {
        return std::nullopt;
    } catch (const HttpProtocolError&) {
        return std::nullopt;
    }
}

static Json discover_firmware(const RomMApi& api, const PlatformIds& platform_ids,
                              Json platforms, const Catalog& stored) {
    auto result = Json::array();

    if (platform_ids && platform_ids->empty())
        return result;

    const auto listed = list_firmware(api);

    if (!listed) {
        for (auto& file : stored.list_firmware())
            if (!platform_ids || std::count(platform_ids->begin(), platform_ids->end(),
                                            file.at("platform_id").get<std::uint64_t>()))
                result.push_back(std::move(file));
        return result;
    }

    const auto& firmware = *listed;

    if (firmware.empty())
        return result;

    if (platforms.is_null())
        platforms = api.get_platforms();

    if (!platforms.is_array())
        throw std::runtime_error("Invalid firmware platform list");

    std::map<std::uint64_t, std::string> platform_folders;

    // Entries that can't be placed are skipped, so the games still sync.
    for (const auto& platform : platforms) {
        try {
            const auto id = number(platform.at("id")).get<std::uint64_t>();
            const auto folder = platform.at("fs_slug").get<std::string>();

            if (safe_segment(folder))
                platform_folders.emplace(id, folder);
        } catch (const std::exception&) {
            continue;
        }
    }

    for (const auto& file : firmware) {
        try {
            if (flag(file, "missing_from_fs"))
                continue;

            const auto remote_id = number(file.at("id")).get<std::uint64_t>();
            const auto platform_id =
                number(file.at("platform_id")).get<std::uint64_t>();

            if (platform_ids && std::find(platform_ids->begin(), platform_ids->end(), platform_id) ==
                                    platform_ids->end())
                continue;

            const auto& folder = platform_folders.at(platform_id);
            const auto filename = file.at("file_name").get<std::string>();
            const auto full_path = file.at("full_path").get<std::string>();

            result.push_back({
                {"file_id", firmware_file_id(remote_id)},
                {"platform_id", platform_id},
                {"platform_slug", folder},
                {"filename", filename},
                {"file_path", optional(file, "file_path")},
                {"full_path", full_path},
                {"virtual_path", firmware_path(folder, filename, full_path)},
                {"size_bytes", number(file.at("file_size_bytes"))},
                {"updated_at", optional(file, "updated_at")},
                {"md5_hash", optional(file, "md5_hash")},
                {"sha1_hash", optional(file, "sha1_hash")},
                {"crc_hash", optional(file, "crc_hash")}
            });
        } catch (const std::exception&) {
            continue;
        }
    }

    return result;
}

constexpr const char* every_platform = "all";

bool holds_platforms(const Catalog& catalog, const PlatformIds& platform_ids) {
    const auto held = catalog.get_info("platforms");
    if (!held || *held == every_platform)
        return held.has_value();
    if (!platform_ids)
        return false;
    const auto ids = Json::parse(*held).get<std::set<std::uint64_t>>();
    return std::all_of(platform_ids->begin(), platform_ids->end(),
                       [&](std::uint64_t id) { return ids.count(id) != 0; });
}

Catalog::Json synchronize_catalog(Catalog& catalog, const RomMApi& api, std::uint64_t page_size,
                                  const PlatformIds& platform_ids, Json platforms,
                                  const Catalog* stored) {
    auto identity = catalog_identity(api);
    auto old = catalog.get_info("identity");
    if (old && *old != identity)
        throw std::runtime_error("Catalog identity mismatch");
    Json roms = Json::array(), files = Json::array();
    // An empty selection means there is nothing to download.
    auto for_each_selected_rom = [&](const std::function<void(const Json&)>& callback) {
        if (!platform_ids || !platform_ids->empty())
            api.for_each_rom(callback, page_size,
                             platform_ids.value_or(std::vector<std::uint64_t>{}));
    };
    for_each_selected_rom(
        [&](const Json& r) {
            auto id = number(r.at("id"));
            bool available = flag(r, "has_file_on_disk") && !flag(r, "missing_from_fs");
            auto list = optional(r, "files");
            if (list.is_null())
                list = Json::array();
            if (!list.is_array() || (available && list.empty()))
                throw std::runtime_error("Missing file metadata");
            auto name = optional(r, "name");
            if (name.is_null() || name == "")
                name = r.at("fs_name");
            auto size = optional(r, "fs_size_bytes");
            if (size.is_null())
                size = 0;
            roms.push_back({{"rom_id", id},
                            {"platform_id", number(r.at("platform_id"))},
                            {"platform_slug", r.at("platform_fs_slug")},
                            {"name", name},
                            {"fs_name", r.at("fs_name")},
                            {"fs_path", optional(r, "fs_path")},
                            {"full_path", optional(r, "full_path")},
                            {"size_bytes", number(size)},
                            {"updated_at", optional(r, "updated_at")},
                            {"has_multiple_files", flag(r, "has_multiple_files")},
                            {"has_nested_single_file", flag(r, "has_nested_single_file")},
                            {"available", available}});
            for (const auto& f : list) {
                if (f.at("rom_id") != id)
                    throw std::runtime_error("Invalid file parent");

                if (!supported_rom_file(f))
                    continue;

                // A Windows host reads a backslash as a folder separator, so the path could leave
                // the library. A Linux server can hold one in a file name: skip just that file.
                if (f.at("full_path").get<std::string>().find('\\') != std::string::npos)
                    continue;

                files.push_back({{"file_id", number(f.at("id"))},
                                 {"rom_id", id},
                                 {"filename", f.at("file_name")},
                                 {"file_path", optional(f, "file_path")},
                                 {"full_path", f.at("full_path")},
                                 {"virtual_path", path_for(r, f)},
                                 {"size_bytes", number(f.at("file_size_bytes"))},
                                 {"category", optional(f, "category")},
                                 {"last_modified", optional(f, "last_modified")},
                                 {"updated_at", optional(f, "updated_at")},
                                 {"md5_hash", optional(f, "md5_hash")},
                                 {"sha1_hash", optional(f, "sha1_hash")},
                                 {"crc_hash", optional(f, "crc_hash")},
                                 {"chd_sha1_hash", optional(f, "chd_sha1_hash")}});
            }
        });
    const auto firmware = discover_firmware(api, platform_ids, std::move(platforms),
                                            stored ? *stored : catalog);
    auto now = std::time(nullptr);
    std::tm utc{};
#ifdef _WIN32
    gmtime_s(&utc, &now);
#else
    gmtime_r(&now, &utc);
#endif
    std::ostringstream timestamp;
    timestamp << std::put_time(&utc, "%Y-%m-%dT%H:%M:%S+00:00");
    catalog.replace(roms, files, identity, timestamp.str(), firmware,
                    platform_ids ? Json(*platform_ids).dump() : every_platform);
    return catalog.stats();
}
} // namespace romm
