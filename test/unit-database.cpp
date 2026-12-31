///
/// Copyright 2018 Oliver Giles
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
#include <gtest/gtest.h>
#include "database.h"

#include <sqlite3.h>
#include <unistd.h>
#include <chrono>
#include <cstdlib>
#include <string>
#include <thread>

class DatabaseTest : public ::testing::Test {
protected:
    DatabaseTest() :
        ::testing::Test(),
        db(openSqliteDatabase(":memory:"))
    {}
    std::unique_ptr<Database> db;
};

TEST_F(DatabaseTest, Exec) {
    EXPECT_FALSE(db->exec("garbage non-sql"));
    EXPECT_TRUE(db->exec("create temporary table test(id int)"));
}

TEST_F(DatabaseTest, Fetch) {
    int n = 0;
    db->stmt("select 2, 'cat', 4294967299").fetch<int, std::string, uint64_t>([&](int i, std::string s, uint64_t ui){
        n++;
        EXPECT_EQ(2, i);
        EXPECT_EQ("cat", s);
        EXPECT_EQ(4294967299, ui);
    });
    EXPECT_EQ(1, n);
}

TEST_F(DatabaseTest, Bind) {
    int n = 0;
    db->stmt("select ? * 2").bind(2).fetch<int>([&](int i){
        n++;
        EXPECT_EQ(4, i);
    });
    EXPECT_EQ(1, n);
}

TEST_F(DatabaseTest, Strings) {
    std::string res;
    db->stmt("select ? || ?").bind("a", "b").fetch<std::string>([&res](std::string s){
        EXPECT_TRUE(res.empty());
        res = s;
    });
    EXPECT_EQ("ab", res);
}

TEST_F(DatabaseTest, MultiRow) {
    ASSERT_TRUE(db->exec("create table test(id int)"));
    int i = 0;
    while(i < 10)
        EXPECT_TRUE(db->stmt("insert into test values(?)").bind(i++).exec());
    i = 0;
    db->stmt("select * from test").fetch<int>([&](int r){
        EXPECT_EQ(i++, r);
    });
    EXPECT_EQ(10, i);
}

TEST_F(DatabaseTest, BinaryData) {
    const std::string data("\x78\x9c\0\xff'\\x", 7);
    ASSERT_TRUE(db->exec("create table test(data bytea)"));
    ASSERT_TRUE(db->stmt("insert into test values(?)").bind(data).exec());
    std::string res;
    db->stmt("select data from test").fetch<std::string>([&](std::string s){
        res = s;
    });
    EXPECT_EQ(data, res);
}

// A database file that another connection (another process, in production: Litestream) can lock.
class DatabaseFileTest : public ::testing::Test {
protected:
    DatabaseFileTest() {
        char tmpl[] = "/tmp/laminar-test-db-XXXXXX";
        int fd = mkstemp(tmpl);
        close(fd);
        path = tmpl;
    }
    ~DatabaseFileTest() {
        for(const char* suffix : {"", "-wal", "-shm", "-journal"})
            unlink((path + suffix).c_str());
    }
    std::string path;
};

TEST_F(DatabaseFileTest, WaitsForALockedDatabase) {
    auto db = openSqliteDatabase(path.c_str());
    ASSERT_TRUE(db->exec("create table t(x int)"));

    // another connection takes the write lock...
    sqlite3* other = nullptr;
    ASSERT_EQ(SQLITE_OK, sqlite3_open(path.c_str(), &other));
    ASSERT_EQ(SQLITE_OK, sqlite3_exec(other, "begin immediate", nullptr, nullptr, nullptr));
    // ...and gives it back after a moment
    std::thread release([other]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        sqlite3_exec(other, "commit", nullptr, nullptr, nullptr);
    });

    // without a busy timeout this returned false at once, and the row was lost
    auto start = std::chrono::steady_clock::now();
    EXPECT_TRUE(db->exec("insert into t values (1)"));
    auto waited = std::chrono::steady_clock::now() - start;
    release.join();
    sqlite3_close(other);

    EXPECT_GE(waited, std::chrono::milliseconds(200));
    int rows = 0;
    db->stmt("select count(*) from t").fetch<int>([&](int n) { rows = n; });
    EXPECT_EQ(1, rows);
}

TEST_F(DatabaseFileTest, FailedStatementReturnsFalse) {
    auto db = openSqliteDatabase(path.c_str());
    EXPECT_FALSE(db->exec("insert into missing_table values (1)"));
}
