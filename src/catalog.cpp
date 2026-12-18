#include "catalog.hpp"
#include "catalog_schema.hpp"
#include "content_id.hpp"

#include <sqlite3.h>
#include <stdexcept>
#include <memory>
#include <limits>
#include <cstdint>


#if defined(__SWITCH__) && defined(ROMM_SWITCH_VALIDATOR_DIAGNOSTICS)

static thread_local int switch_sqlite_error = 0;
static thread_local const char* switch_sqlite_operation = "None";

extern "C" void romm_switch_reset_sqlite_error() noexcept {
    switch_sqlite_error = 0;
    switch_sqlite_operation = "None";
}

extern "C" int romm_switch_sqlite_error() noexcept {
    return switch_sqlite_error;
}

extern "C" const char* romm_switch_sqlite_operation() noexcept {
    return switch_sqlite_operation;
}

static void record_switch_sqlite_error(
    sqlite3* db, const char* operation, int fallback
) noexcept {
    switch_sqlite_error = db ? sqlite3_extended_errcode(db) : fallback;
    if (switch_sqlite_error == SQLITE_OK)
        switch_sqlite_error = fallback;
    switch_sqlite_operation = operation;
}

#define ROMM_SQLITE_ERROR(db, operation, code) \
    record_switch_sqlite_error(db, operation, code)

#else

#define ROMM_SQLITE_ERROR(db, operation, code) ((void)0)

#endif

namespace romm {
namespace {

void execute(sqlite3* db, const char* sql) {
    const auto rc = sqlite3_exec(db, sql, nullptr, nullptr, nullptr);
    if (rc != SQLITE_OK) {
        ROMM_SQLITE_ERROR(db, "SQL execution", rc);
        throw std::runtime_error("Catalog SQL operation failed");
    }
}

class Statement {
  public:
    Statement(sqlite3* db, const char* sql) {
        const auto rc = sqlite3_prepare_v2(db, sql, -1, &statement_, nullptr);
        if (rc != SQLITE_OK) {
            ROMM_SQLITE_ERROR(db, "Prepare statement", rc);
            sqlite3_finalize(statement_);
            throw std::runtime_error("Unable to prepare catalog statement");
        }
    }

    ~Statement() {
        sqlite3_finalize(statement_);
    }

    Statement(const Statement&) = delete;
    Statement& operator=(const Statement&) = delete;

    void bind(int index, const std::string& value) {
        if (value.size() > static_cast<std::size_t>(std::numeric_limits<int>::max()))
            throw std::runtime_error("Catalog value too large");

        if (sqlite3_bind_text(statement_, index, value.data(), static_cast<int>(value.size()),
                              SQLITE_TRANSIENT) != SQLITE_OK)
            throw std::runtime_error("Unable to bind catalog value");
    }

    void bind_value(int index, const Catalog::Json& value) {
        int result = SQLITE_ERROR;

        if (value.is_null()) {
            result = sqlite3_bind_null(statement_, index);
        } else if (value.is_string()) {
            bind(index, value.get<std::string>());
            return;
        } else if (value.is_boolean()) {
            result = sqlite3_bind_int(statement_, index, value.get<bool>() ? 1 : 0);
        } else if (value.is_number_unsigned()) {
            const auto number = value.get<std::uint64_t>();

            if (number > static_cast<std::uint64_t>(std::numeric_limits<sqlite3_int64>::max()))
                throw std::runtime_error("Catalog integer exceeds SQLite range");

            result = sqlite3_bind_int64(statement_, index, static_cast<sqlite3_int64>(number));
        } else if (value.is_number_integer()) {
            result = sqlite3_bind_int64(statement_, index, value.get<sqlite3_int64>());
        } else {
            throw std::runtime_error("Unsupported catalog value type");
        }

        if (result != SQLITE_OK)
            throw std::runtime_error("Unable to bind catalog value");
    }

    void reset() {
        if (sqlite3_reset(statement_) != SQLITE_OK ||
            sqlite3_clear_bindings(statement_) != SQLITE_OK)
            throw std::runtime_error("Unable to reset catalog statement");
    }

    bool next() {
        const auto result = sqlite3_step(statement_);

        if (result == SQLITE_ROW)
            return true;

        if (result == SQLITE_DONE)
            return false;

        ROMM_SQLITE_ERROR(sqlite3_db_handle(statement_), "Step statement", result);
        throw std::runtime_error("Catalog statement execution failed");
    }

    Catalog::Json row() const {
        auto result = Catalog::Json::object();

        for (int i = 0; i < sqlite3_column_count(statement_); ++i) {

            const std::string name = sqlite3_column_name(statement_, i);

            switch (sqlite3_column_type(statement_, i)) {
            case SQLITE_INTEGER:
                result[name] = sqlite3_column_int64(statement_, i);
                break;

            case SQLITE_TEXT: {
                const auto* text = sqlite3_column_text(statement_, i);

                if (!text)
                    throw std::runtime_error("Unable to read catalog text");

                result[name] = std::string(reinterpret_cast<const char*>(text),
                                           sqlite3_column_bytes(statement_, i));
                break;
            }

            case SQLITE_NULL:
                result[name] = nullptr;
                break;

            case SQLITE_FLOAT:
                result[name] = sqlite3_column_double(statement_, i);
                break;

            default:
                throw std::runtime_error("Unexpected catalog column type");
            }
        }

        return result;
    }

  private:
    sqlite3_stmt* statement_ = nullptr;
};

bool allowed(const Catalog::Json& row, const Catalog::Platforms& platforms) {
    return !platforms || platforms->count(row.at("platform_slug").get<std::string>()) != 0;
}

} // namespace

Catalog::Catalog(const std::filesystem::path& path) {
    if (path.empty())
        throw std::invalid_argument("Catalog path required");

    if (!path.parent_path().empty())
        std::filesystem::create_directories(path.parent_path());

    const auto filename = path.u8string();

    const auto rc = sqlite3_open_v2(filename.c_str(), &db_,
                        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX,
                        nullptr);
    if (rc != SQLITE_OK) {
        ROMM_SQLITE_ERROR(db_, "Open database", rc);

        sqlite3_close(db_);
        db_ = nullptr;

        throw std::runtime_error("Unable to open catalog database");
    }

    try {
        const auto rc = sqlite3_busy_timeout(db_, 5000);
        if (rc != SQLITE_OK) {
            ROMM_SQLITE_ERROR(db_, "Configure busy timeout", rc);
            throw std::runtime_error("Unable to configure catalog timeout");
        }

        execute(db_, "PRAGMA foreign_keys = ON");
    } catch (...) {
        sqlite3_close(db_);
        db_ = nullptr;
        throw;
    }
}

Catalog::~Catalog() {
    sqlite3_close(db_);
}

void Catalog::initialize() {
    std::lock_guard<std::mutex> lock(mutex_);
    int version = 0;

    {
        Statement statement(db_, "PRAGMA user_version");

        if (!statement.next())
            throw std::runtime_error("Unable to read catalog schema version");

        version = statement.row().at("user_version").get<int>();

        if (version != 0 && version != 1 && version != 2)
            throw std::runtime_error("Unsupported catalog schema");
    }

    execute(db_, "BEGIN IMMEDIATE");

    try {
        execute(db_, catalog_schema);
        if (version == 1)
            execute(db_, "DELETE FROM catalog_info WHERE key = 'last_sync'");
        execute(db_, "PRAGMA user_version = 2");
        execute(db_, "COMMIT");
    } catch (...) {
        sqlite3_exec(db_, "ROLLBACK", nullptr, nullptr, nullptr);
        throw;
    }
}

void Catalog::set_info(const std::string& key, const std::string& value) {
    std::lock_guard<std::mutex> lock(mutex_);

    Statement statement(db_, R"SQL(
        INSERT INTO catalog_info (key, value)
        VALUES (?, ?)
        ON CONFLICT(key) DO UPDATE
        SET value = excluded.value
    )SQL");

    statement.bind(1, key);
    statement.bind(2, value);
    statement.next();
}

std::optional<std::string> Catalog::get_info(const std::string& key) const {
    std::lock_guard<std::mutex> lock(mutex_);

    Statement statement(db_, R"SQL(
        SELECT value FROM catalog_info WHERE key = ?
    )SQL");

    statement.bind(1, key);

    if (!statement.next())
        return std::nullopt;

    return statement.row().at("value").get<std::string>();
}

void Catalog::replace(const Json& roms, const Json& files, const std::string& identity,
                      const std::string& timestamp, const Json& firmware,
                      const std::string& platforms) {
    if (!roms.is_array() || !files.is_array() || !firmware.is_array() ||
        identity.size() != 64 ||
        identity.find_first_not_of("0123456789abcdef") != std::string::npos || timestamp.empty())
        throw std::invalid_argument("Invalid catalog replacement metadata");

    std::lock_guard<std::mutex> lock(mutex_);

    execute(db_, "BEGIN IMMEDIATE");

    try {
        {
            Statement existing(db_, R"SQL(
                SELECT key, value FROM catalog_info
                WHERE key IN (
                    'identity', 'last_sync', 'server', 'username'
                )
            )SQL");

            bool identified = false;
            bool synchronized = false;

            while (existing.next()) {
                const auto row = existing.row();
                const auto key = row.at("key").get<std::string>();

                if (key == "identity") {
                    if (row.at("value") != identity)
                        throw std::runtime_error("Catalog account identity mismatch");

                    identified = true;
                } else if (key == "last_sync") {
                    synchronized = true;
                } else {
                    throw std::runtime_error("Legacy catalog requires identity migration");
                }
            }

            if (synchronized && !identified)
                throw std::runtime_error("Catalog identity missing");
        }

        execute(db_, "DELETE FROM firmware_files");
        execute(db_, "DELETE FROM files");
        execute(db_, "DELETE FROM roms");

        Statement insert_rom(db_, R"SQL(
            INSERT INTO roms (
                rom_id, platform_id, platform_slug,
                name, fs_name, fs_path, full_path,
                size_bytes, updated_at, has_multiple_files,
                has_nested_single_file, available
            ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
        )SQL");

        const char* rom_fields[] = {"rom_id",
                                    "platform_id",
                                    "platform_slug",
                                    "name",
                                    "fs_name",
                                    "fs_path",
                                    "full_path",
                                    "size_bytes",
                                    "updated_at",
                                    "has_multiple_files",
                                    "has_nested_single_file",
                                    "available"};

        for (const auto& rom : roms) {
            int index = 1;

            for (const auto* field : rom_fields)
                insert_rom.bind_value(index++, rom.at(field));

            insert_rom.next();
            insert_rom.reset();
        }

        Statement insert_file(db_, R"SQL(
            INSERT INTO files (
                file_id, rom_id, filename, file_path,
                full_path, virtual_path, size_bytes,
                category, last_modified, updated_at,
                md5_hash, sha1_hash, crc_hash, chd_sha1_hash
            ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
        )SQL");

        const char* file_fields[] = {"file_id",       "rom_id",       "filename",   "file_path",
                                     "full_path",     "virtual_path", "size_bytes", "category",
                                     "last_modified", "updated_at",   "md5_hash",   "sha1_hash",
                                     "crc_hash",      "chd_sha1_hash"};

        for (const auto& file : files) {
            if (is_firmware_file_id(file.at("file_id").get<std::uint64_t>()))
                throw std::runtime_error("ROM file identifier collides with firmware namespace");

            if (file.at("virtual_path").get<std::string>().rfind("/.firmware/", 0) == 0)
                throw std::runtime_error("ROM path collides with firmware namespace");

            int index = 1;

            for (const auto* field : file_fields)
                insert_file.bind_value(index++, file.at(field));

            insert_file.next();
            insert_file.reset();
        }

        Statement insert_firmware(db_, R"SQL(
            INSERT INTO firmware_files (
                file_id, platform_id, platform_slug, filename,
                file_path, full_path, virtual_path, size_bytes,
                updated_at, md5_hash, sha1_hash, crc_hash
            ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
        )SQL");

        const char* firmware_fields[] = {
            "file_id", "platform_id", "platform_slug", "filename",
            "file_path", "full_path", "virtual_path", "size_bytes",
            "updated_at", "md5_hash", "sha1_hash", "crc_hash"
        };

        for (const auto& file : firmware) {
            if (!is_firmware_file_id(file.at("file_id").get<std::uint64_t>()))
                throw std::runtime_error("Invalid firmware content identifier");

            if (file.at("virtual_path").get<std::string>().rfind("/.firmware/", 0) != 0)
                throw std::runtime_error("Invalid firmware virtual path");

            int index = 1;

            for (const auto* field : firmware_fields)
                insert_firmware.bind_value(index++, file.at(field));

            insert_firmware.next();
            insert_firmware.reset();
        }

        Statement info(db_, R"SQL(
            INSERT INTO catalog_info (key, value)
            VALUES (?, ?)
            ON CONFLICT(key) DO UPDATE
            SET value = excluded.value
        )SQL");

        const auto store = [&](const std::string& key, const std::string& value) {
            info.bind(1, key);
            info.bind(2, value);
            info.next();
            info.reset();
        };

        store("identity", identity);
        store("last_sync", timestamp);
        store("rom_count", std::to_string(roms.size()));
        store("file_count", std::to_string(files.size()));
        store("firmware_count", std::to_string(firmware.size()));
        store("platforms", platforms);

        Statement total(db_, R"SQL(
            SELECT COALESCE(SUM(size_bytes), 0) AS total
            FROM files
        )SQL");

        if (!total.next())
            throw std::runtime_error("Unable to calculate catalog size");

        store("total_bytes", std::to_string(total.row().at("total").get<sqlite3_int64>()));

        execute(db_, "COMMIT");
    } catch (...) {
        sqlite3_exec(db_, "ROLLBACK", nullptr, nullptr, nullptr);
        throw;
    }
}

Catalog::Json Catalog::stats() const {
    std::lock_guard<std::mutex> lock(mutex_);

    Statement statement(db_, R"SQL(
        SELECT
            (SELECT COUNT(*) FROM roms) AS roms,
            (SELECT COUNT(*) FROM files) AS files,
            (SELECT COUNT(DISTINCT platform_slug)
                FROM roms) AS platforms,
            (SELECT COALESCE(SUM(size_bytes), 0)
                FROM files) AS size_bytes,
            (SELECT COUNT(*) FROM firmware_files) AS firmware_files,
            (SELECT COALESCE(SUM(size_bytes), 0)
                FROM firmware_files) AS firmware_size_bytes
    )SQL");

    if (!statement.next())
        throw std::runtime_error("Unable to read catalog statistics");

    return statement.row();
}

Catalog::Json Catalog::list_files(const Platforms& platforms) const {
    std::lock_guard<std::mutex> lock(mutex_);

    Statement statement(db_, R"SQL(
        SELECT *
        FROM streamable_files
        ORDER BY virtual_path
    )SQL");

    auto result = Json::array();

    while (statement.next()) {
        auto row = statement.row();

        if (allowed(row, platforms))
            result.push_back(std::move(row));
    }

    return result;
}

Catalog::Json Catalog::list_firmware() const {
    std::lock_guard<std::mutex> lock(mutex_);

    Statement statement(db_, "SELECT * FROM firmware_files ORDER BY virtual_path");

    auto result = Json::array();

    while (statement.next())
        result.push_back(statement.row());

    return result;
}

std::optional<Catalog::Json> Catalog::lookup(const std::string& virtual_path,
                                             const Platforms& platforms) const {
    std::lock_guard<std::mutex> lock(mutex_);

    Statement statement(db_, R"SQL(
        SELECT *
        FROM streamable_files
        WHERE virtual_path = ?
    )SQL");

    statement.bind(1, virtual_path);

    if (!statement.next())
        return std::nullopt;

    auto row = statement.row();

    if (!allowed(row, platforms))
        return std::nullopt;

    return row;
}

} // namespace romm
