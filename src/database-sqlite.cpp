///
/// Copyright 2015-2018 Oliver Giles
///
/// This file is part of Laminar
///
/// Laminar is free software: you can redistribute it and/or modify
/// it under the terms of the GNU General Public License as published by
/// the Free Software Foundation, either version 3 of the License, or
/// (at your option) any later version.
///
/// Laminar is distributed in the hope that it will be useful,
/// but WITHOUT ANY WARRANTY; without even the implied warranty of
/// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
/// GNU General Public License for more details.
///
/// You should have received a copy of the GNU General Public License
/// along with Laminar.  If not, see <http://www.gnu.org/licenses/>
///
#include "database.h"
#include "log.h"

#include <sqlite3.h>

namespace {

class SqliteStatement final : public Database::StatementImpl {
public:
    SqliteStatement(sqlite3* db, const char* query) {
        if(sqlite3_prepare_v2(db, query, -1, &stmt, nullptr) != SQLITE_OK) {
            LLOG(ERROR, "SQL statement could not be prepared", sqlite3_errmsg(db), query);
        }
    }

    ~SqliteStatement() override {
        sqlite3_finalize(stmt);
    }

    void bindInt(int i, int64_t value) override {
        sqlite3_bind_int64(stmt, i, value);
    }

    void bindText(int i, const char* data, size_t size) override {
        sqlite3_bind_text(stmt, i, data, static_cast<int>(size), nullptr);
    }

    bool exec() override {
        if(!stmt) // not prepared, already logged
            return false;
        int rc = sqlite3_step(stmt);
        if(rc != SQLITE_DONE) {
            LLOG(ERROR, "SQL statement failed", sqlite3_errmsg(sqlite3_db_handle(stmt)), sqlite3_sql(stmt));
        }
        return rc == SQLITE_DONE;
    }

    bool row() override {
        return sqlite3_step(stmt) == SQLITE_ROW;
    }

    int64_t fetchInt(int col) override {
        return sqlite3_column_int64(stmt, col);
    }

    double fetchDouble(int col) override {
        return sqlite3_column_double(stmt, col);
    }

    std::string fetchText(int col) override {
        // the order matters: sqlite3_column_text may convert the value and change its size
        const unsigned char* text = sqlite3_column_text(stmt, col);
        if(!text) // NULL
            return std::string();
        return std::string(reinterpret_cast<const char*>(text), sqlite3_column_bytes(stmt, col));
    }

private:
    sqlite3_stmt* stmt = nullptr;
};

class SqliteDatabase final : public Database {
public:
    SqliteDatabase(const char* path) {
        sqlite3_open(path, &hdl);
        // Another process may use the same database (e.g. Litestream replicating it). Wait for its lock
        // instead of failing at once with SQLITE_BUSY, which exec() would hide from the caller.
        sqlite3_busy_timeout(hdl, 30000);
    }

    ~SqliteDatabase() override {
        sqlite3_close(hdl);
    }

private:
    std::unique_ptr<StatementImpl> prepare(const char* query) override {
        return std::make_unique<SqliteStatement>(hdl, query);
    }

    sqlite3* hdl;
};

} // namespace

std::unique_ptr<Database> openSqliteDatabase(const char* path) {
    auto db = std::make_unique<SqliteDatabase>(path);

    // Prepare database for first use
    // TODO: error handling
    const char *create_table_stmt =
        "CREATE TABLE IF NOT EXISTS builds("
        "name TEXT, number INT UNSIGNED, node TEXT, queuedAt INT, "
        "startedAt INT, completedAt INT, result INT, output TEXT, "
        "outputLen INT, parentJob TEXT, parentBuild INT, reason TEXT, "
        "PRIMARY KEY (name, number DESC))";
    db->exec(create_table_stmt);

    // Migrate from (name, number) primary key to (name, number DESC).
    // SQLite does not allow to alter primary key of existing table, so
    // we have to create a new table.
    db->stmt("SELECT sql LIKE '%, PRIMARY KEY (name, number))' "
             "FROM sqlite_master WHERE type = 'table' AND name = 'builds'")
    .fetch<int>([&](int has_old_index) {
        if (has_old_index) {
            LLOG(INFO, "Migrating table to the new primary key");
            db->exec("BEGIN TRANSACTION");
            db->exec("ALTER TABLE builds RENAME TO builds_old");
            db->exec(create_table_stmt);
            db->exec("INSERT INTO builds SELECT * FROM builds_old");
            db->exec("DROP TABLE builds_old");
            db->exec("COMMIT");
        }
    });

    return db;
}
