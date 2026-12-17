#include "catalog_sync.hpp"
#ifdef ROMM_CRYPTO_MBEDTLS
#include <mbedtls/md.h>
#else
#include <openssl/evp.h>
#endif
#include <ctime>
#include <sstream>
#include <iomanip>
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
Catalog::Json synchronize_catalog(Catalog& catalog, const RomMApi& api, std::uint64_t page_size,
                                  const std::optional<std::vector<std::uint64_t>>& platform_ids) {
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
    auto now = std::time(nullptr);
    std::tm utc{};
#ifdef _WIN32
    gmtime_s(&utc, &now);
#else
    gmtime_r(&now, &utc);
#endif
    std::ostringstream timestamp;
    timestamp << std::put_time(&utc, "%Y-%m-%dT%H:%M:%S+00:00");
    catalog.replace(roms, files, identity, timestamp.str());
    return catalog.stats();
}
} // namespace romm
