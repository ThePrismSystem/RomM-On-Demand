#pragma once
#include "catalog.hpp"
#include "romm_api.hpp"
#include <optional>
#include <set>
#include <string>
#include <vector>
namespace romm {
std::string catalog_identity(const RomMApi& api);
struct PlatformSelection {
    std::vector<std::uint64_t> ids;
    std::set<std::string> folders;
};
// The RomM platforms (from /api/platforms) whose slug, such as "ngc", or folder name, such as
// "gc", is in wanted: their ids, and the folder names their ROMs are stored under.
PlatformSelection select_platforms(const Catalog::Json& platforms,
                                   const std::set<std::string>& wanted);
// platform_ids limits the download to those platforms; std::nullopt downloads every platform.
Catalog::Json
synchronize_catalog(Catalog& catalog, const RomMApi& api, std::uint64_t page_size = 100,
                    const std::optional<std::vector<std::uint64_t>>& platform_ids = std::nullopt);
} // namespace romm
