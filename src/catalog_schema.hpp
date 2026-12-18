#pragma once

namespace romm {

inline constexpr const char* catalog_schema = R"SQL(
CREATE TABLE IF NOT EXISTS catalog_info (
    key TEXT PRIMARY KEY,
    value TEXT NOT NULL
);

CREATE TABLE IF NOT EXISTS roms (
    rom_id INTEGER PRIMARY KEY,
    platform_id INTEGER NOT NULL,
    platform_slug TEXT NOT NULL,
    name TEXT NOT NULL,
    fs_name TEXT NOT NULL,
    fs_path TEXT,
    full_path TEXT,
    size_bytes INTEGER NOT NULL CHECK (size_bytes >= 0),
    updated_at TEXT,
    has_multiple_files INTEGER NOT NULL DEFAULT 0,
    has_nested_single_file INTEGER NOT NULL DEFAULT 0,
    available INTEGER NOT NULL DEFAULT 1
);

CREATE TABLE IF NOT EXISTS files (
    file_id INTEGER PRIMARY KEY,
    rom_id INTEGER NOT NULL,
    filename TEXT NOT NULL,
    file_path TEXT,
    full_path TEXT NOT NULL,
    virtual_path TEXT NOT NULL UNIQUE,
    size_bytes INTEGER NOT NULL CHECK (size_bytes >= 0),
    category TEXT,
    last_modified TEXT,
    updated_at TEXT,
    md5_hash TEXT,
    sha1_hash TEXT,
    crc_hash TEXT,
    chd_sha1_hash TEXT,

    FOREIGN KEY (rom_id)
        REFERENCES roms (rom_id)
        ON DELETE CASCADE
);

CREATE TABLE IF NOT EXISTS firmware_files (
    file_id INTEGER PRIMARY KEY CHECK (
        file_id > 4503599627370496
        AND file_id < 9007199254740992
    ),
    platform_id INTEGER NOT NULL,
    platform_slug TEXT NOT NULL,
    filename TEXT NOT NULL,
    file_path TEXT,
    full_path TEXT NOT NULL,
    virtual_path TEXT NOT NULL UNIQUE,
    size_bytes INTEGER NOT NULL CHECK (size_bytes >= 0),
    updated_at TEXT,
    md5_hash TEXT,
    sha1_hash TEXT,
    crc_hash TEXT
);

CREATE INDEX IF NOT EXISTS idx_firmware_platform
    ON firmware_files (platform_slug);

-- Recreated each time, so a catalog made by an earlier version gets the current columns.
DROP VIEW IF EXISTS streamable_files;

CREATE VIEW streamable_files AS
    SELECT files.*, roms.platform_slug, roms.name AS rom_name
    FROM files JOIN roms USING (rom_id)
    WHERE roms.available = 1

    UNION ALL

    SELECT file_id, NULL AS rom_id, filename, file_path,
           full_path, virtual_path, size_bytes,
           'firmware' AS category, NULL AS last_modified,
           updated_at, md5_hash, sha1_hash, crc_hash,
           NULL AS chd_sha1_hash, platform_slug, NULL AS rom_name
    FROM firmware_files;

CREATE INDEX IF NOT EXISTS idx_roms_platform
    ON roms (platform_slug);

CREATE INDEX IF NOT EXISTS idx_files_rom
    ON files (rom_id);
)SQL";

}
