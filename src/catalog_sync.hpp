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
using PlatformIds = std::optional<std::vector<std::uint64_t>>; // std::nullopt: every platform
// Downloads the catalog of the given platforms. `platforms` is the server's platform list when it
// is known already. When the server can't list its firmware, the catalog gets the firmware in
// `stored`, or keeps its own without one.
Catalog::Json synchronize_catalog(Catalog& catalog, const RomMApi& api,
                                  std::uint64_t page_size = 100,
                                  const PlatformIds& platform_ids = std::nullopt,
                                  Catalog::Json platforms = nullptr,
                                  const Catalog* stored = nullptr);
// Whether the last synchronization included these platforms.
bool holds_platforms(const Catalog& catalog, const PlatformIds& platform_ids);
} // namespace romm
