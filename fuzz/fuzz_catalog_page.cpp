// Fuzzes the catalog download with the answers of a server: the input is the platform list, the
// firmware list and a page of ROMs, split at the first two NUL bytes.
#include "catalog.hpp"
#include "catalog_sync.hpp"
#include "romm_api.hpp"

#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <string>
#include <unistd.h>

namespace {

romm::HttpResponse answer(const std::string& body) {
    romm::HttpResponse response;
    response.status = 200;
    response.body.assign(body.begin(), body.end());
    return response;
}

// A path the catalog shows to a host: from the root, with no empty, "." or ".." part and no
// backslash, so that it can't name a place outside the library.
bool safe(const std::string& path) {
    if (path.size() < 2 || path[0] != '/' || path.find('\\') != std::string::npos)
        return false;
    std::size_t start = 1;
    for (;;) {
        const auto end = path.find('/', start);
        const auto part = path.substr(start, end == std::string::npos ? end : end - start);
        if (part.empty() || part == "." || part == "..")
            return false;
        if (end == std::string::npos)
            return true;
        start = end + 1;
    }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const std::string input(reinterpret_cast<const char*>(data), size);
    const auto first = input.find('\0');
    const auto second = first == std::string::npos ? first : input.find('\0', first + 1);
    if (second == std::string::npos)
        return 0;
    const auto platforms = input.substr(0, first);
    const auto firmware = input.substr(first + 1, second - first - 1);
    const auto roms = input.substr(second + 1);

    romm::RomMApi api("https://example.invalid", "fuzz", "fuzz",
                      [&](const std::string& url, const auto&, const auto&) {
                          if (url.find("/api/platforms") != std::string::npos)
                              return answer(platforms);
                          if (url.find("/api/firmware") != std::string::npos)
                              return answer(firmware);
                          // One page: a later offset gets an empty one, so that a large total
                          // doesn't ask for the same page forever.
                          if (url.find("&offset=0&") == std::string::npos)
                              return answer(R"({"total":0,"items":[]})");
                          return answer(roms);
                      });
    const auto path = std::filesystem::temp_directory_path() /
                      ("romm-fuzz-catalog-" + std::to_string(::getpid()) + ".db");
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
    {
        romm::Catalog catalog(path);
        catalog.initialize();
        bool synchronized = true;
        try {
            romm::synchronize_catalog(catalog, api);
        } catch (const std::exception&) {
            synchronized = false; // the engine rejected the answers
        }
        if (synchronized)
            for (const auto& file : catalog.list_files())
                if (!safe(file.at("virtual_path").get<std::string>()))
                    __builtin_trap();
    }
    for (const char* suffix : {"", "-wal", "-shm", "-journal"})
        std::filesystem::remove(path.string() + suffix, ignored);
    return 0;
}
