#pragma once
#include "catalog.hpp"
#include "romm_api.hpp"
namespace romm {
std::string catalog_identity(const RomMApi& api);
// When the server can't list its firmware, the catalog gets the firmware in `stored`, or keeps its
// own without one.
Catalog::Json synchronize_catalog(Catalog& catalog, const RomMApi& api,
                                  std::uint64_t page_size = 100,
                                  const Catalog* stored = nullptr);
} // namespace romm
