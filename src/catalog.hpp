#ifndef ROMM_CATALOG_HPP
#define ROMM_CATALOG_HPP

#include <filesystem>
#include <optional>
#include <set>
#include <string>
#include <mutex>
#include <nlohmann/json.hpp>

struct sqlite3;

namespace romm {

class Catalog {
  public:
    using Json = nlohmann::json;
    using Platforms = std::optional<std::set<std::string>>;

    explicit Catalog(const std::filesystem::path& path);
    ~Catalog();

    Catalog(const Catalog&) = delete;
    Catalog& operator=(const Catalog&) = delete;

    void initialize();

    void set_info(const std::string& key, const std::string& value);

    std::optional<std::string> get_info(const std::string& key) const;

    void replace(const Json& roms, const Json& files, const std::string& identity,
                 const std::string& timestamp,
                 const Json& firmware = Json::array(), const std::string& platforms = "all");

    Json stats() const;

    Json list_files(const Platforms& platforms = std::nullopt) const;

    Json list_firmware() const;

    std::optional<Json> lookup(const std::string& virtual_path,
                               const Platforms& platforms = std::nullopt) const;

  private:
    sqlite3* db_ = nullptr;
    mutable std::mutex mutex_;
};

} // namespace romm

#endif
