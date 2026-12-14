#pragma once

#include <sqlite3.h>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <thread>
#include <exception>
#include <memory>

namespace switch_sqlite_probe {

inline void require(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

struct Database {
    sqlite3* db = nullptr;

    explicit Database(const std::string& path) {
        int rc = sqlite3_open_v2(
            path.c_str(), &db,
            SQLITE_OPEN_READWRITE |
            SQLITE_OPEN_CREATE |
            SQLITE_OPEN_FULLMUTEX,
            nullptr
        );

        if (rc != SQLITE_OK) {
            std::string message =
                "SQLite open failed: " + std::to_string(rc);

            if (db) {
                message += " ";
                message += sqlite3_errmsg(db);
                sqlite3_close(db);
                db = nullptr;
            }

            throw std::runtime_error(message);
        }
    }

    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;

    ~Database() {
        if (db)
            sqlite3_close(db);
    }

    void exec(const char* sql) {
        int rc = sqlite3_exec(db, sql, nullptr, nullptr, nullptr);

        if (rc != SQLITE_OK)
            throw std::runtime_error(
                "SQLite rc=" +
                std::to_string(sqlite3_extended_errcode(db)) +
                " " + sqlite3_errmsg(db)
            );
    }

    std::string scalar(const char* sql) {
        sqlite3_stmt* statement = nullptr;

        int rc = sqlite3_prepare_v2(
            db, sql, -1, &statement, nullptr
        );

        std::unique_ptr<
            sqlite3_stmt,
            decltype(&sqlite3_finalize)
        > guard(statement, sqlite3_finalize);

        if (rc != SQLITE_OK)
            throw std::runtime_error(
                "SQLite prepare rc=" + std::to_string(rc) +
                " " + sqlite3_errmsg(db)
            );

        rc = sqlite3_step(statement);

        if (rc != SQLITE_ROW)
            throw std::runtime_error(
                "SQLite step rc=" + std::to_string(rc) +
                " " + sqlite3_errmsg(db)
            );

        const unsigned char* text =
            sqlite3_column_text(statement, 0);

        require(text != nullptr, "SQLite returned NULL");

        return reinterpret_cast<const char*>(text);
    }
};

template<class Report>
void run(const std::string& state, Report report) {
    namespace fs = std::filesystem;

    auto test = [&](const char* name, auto operation) {
        report(std::string("RUN: SQLite ") + name);

        try {
            operation();
            report(std::string("PASS: SQLite ") + name);
        } catch (const std::exception& e) {
            report(std::string("FAIL: SQLite ") +
                   name + ": " + e.what());
            throw;
        }
    };

    report("===== NATIVE SQLITE VALIDATION =====");
    report(std::string("SQLite version: ") +
           sqlite3_libversion());

    test("native VFS registration", [&] {
        auto* vfs = sqlite3_vfs_find(nullptr);

        require(vfs != nullptr, "No default SQLite VFS");

        report(std::string("SQLite default VFS: ") + vfs->zName);

        require(std::string(vfs->zName) == "nx",
                "Native nx VFS is not the default");

        require(sqlite3_threadsafe() != 0,
                "SQLite compiled without thread safety");
    });

    test("in-memory database", [&] {
        Database db(":memory:");

        db.exec("CREATE TABLE probe(id INTEGER PRIMARY KEY, value TEXT)");
        db.exec("BEGIN IMMEDIATE");
        db.exec("INSERT INTO probe VALUES(1,'memory')");
        db.exec("COMMIT");

        require(db.scalar(
            "SELECT value FROM probe WHERE id=1"
        ) == "memory", "Memory database mismatch");

        require(db.scalar("PRAGMA integrity_check") == "ok",
                "Memory database integrity failure");
    });

    test("temporary tables", [&] {
        Database db(":memory:");

        db.exec("CREATE TEMP TABLE probe(value TEXT)");
        db.exec("INSERT INTO probe VALUES('temporary')");

        require(db.scalar(
            "SELECT value FROM probe"
        ) == "temporary", "Temporary table mismatch");
    });

    // Allocate a new directory without touching any existing
    // catalog, probe database, settings, or report files.

    fs::path directory;

    test("isolated SD probe directory", [&] {
        for (unsigned i = 0; i < 1000; ++i) {
            auto candidate = fs::path(state) /
                ("sqlite-probe-" + std::to_string(i));

            if (fs::create_directory(candidate)) {
                directory = candidate;
                break;
            }
        }

        require(!directory.empty(),
                "Cannot allocate probe directory");
    });

    const std::string path =
        (directory / "probe.db").string();

    try {
        {
            std::unique_ptr<Database> connection;

            test("SD database open", [&] {
                connection = std::make_unique<Database>(path);
            });

            auto& db = *connection;

            test("DELETE journal mode", [&] {
                require(db.scalar(
                    "PRAGMA journal_mode=DELETE"
                ) == "delete", "Unexpected journal mode");

                db.exec("PRAGMA synchronous=FULL");
                db.exec("PRAGMA foreign_keys=ON");
            });

            test("begin transaction", [&] {
                db.exec("BEGIN IMMEDIATE");
            });

            test("create schema", [&] {
                db.exec(
                    "CREATE TABLE probe("
                    "id INTEGER PRIMARY KEY, "
                    "value BLOB NOT NULL)"
                );
            });

            test("commit schema", [&] {
                db.exec("COMMIT");
            });

            test("database growth and committed writes", [&] {
                db.exec("BEGIN IMMEDIATE");

                db.exec(
                    "WITH RECURSIVE seq(n) AS ("
                    "SELECT 1 UNION ALL "
                    "SELECT n+1 FROM seq WHERE n<256"
                    ") INSERT INTO probe "
                    "SELECT n, zeroblob(1024) FROM seq"
                );

                db.exec("COMMIT");

                require(db.scalar(
                    "SELECT count(*) FROM probe"
                ) == "256", "Unexpected row count");

                require(db.scalar(
                    "SELECT sum(length(value)) FROM probe"
                ) == "262144", "Unexpected data size");
            });

            test("rollback transaction", [&] {
                db.exec("BEGIN IMMEDIATE");
                db.exec("DELETE FROM probe");
                db.exec("ROLLBACK");

                require(db.scalar(
                    "SELECT count(*) FROM probe"
                ) == "256", "Rollback lost committed rows");
            });

            test("multiple connections and locking", [&] {
                Database other(path);

                require(other.scalar(
                    "SELECT count(*) FROM probe"
                ) == "256", "Second connection mismatch");

                db.exec("BEGIN IMMEDIATE");

                int rc = sqlite3_exec(
                    other.db, "BEGIN IMMEDIATE",
                    nullptr, nullptr, nullptr
                );

                if (rc == SQLITE_OK)
                    other.exec("ROLLBACK");

                db.exec("ROLLBACK");

                require((rc & 0xff) == SQLITE_BUSY,
                        "Competing writer was not blocked");

                other.exec("BEGIN IMMEDIATE");
                other.exec("ROLLBACK");
            });

            test("database access from another thread", [&] {
                std::exception_ptr error;

                std::thread worker([&] {
                    try {
                        Database other(path);

                        require(other.scalar(
                            "SELECT count(*) FROM probe"
                        ) == "256", "Thread read mismatch");

                    } catch (...) {
                        error = std::current_exception();
                    }
                });

                worker.join();

                if (error)
                    std::rethrow_exception(error);
            });

            test("integrity before close", [&] {
                require(db.scalar(
                    "PRAGMA integrity_check"
                ) == "ok", "Database integrity failure");
            });
        }

        test("close and reopen", [&] {
            Database db(path);

            require(db.scalar(
                "SELECT count(*) FROM probe"
            ) == "256", "Committed rows were not persisted");

            require(db.scalar(
                "SELECT sum(length(value)) FROM probe"
            ) == "262144", "Persisted data size mismatch");

            require(db.scalar(
                "PRAGMA integrity_check"
            ) == "ok", "Reopened database integrity failure");
        });

        test("probe cleanup", [&] {
            fs::remove_all(directory);
        });

    } catch (...) {
        report("SQLite probe files retained for troubleshooting");
        throw;
    }

    report("PASS: Native SQLite validation complete");
}

} // namespace switch_sqlite_probe
