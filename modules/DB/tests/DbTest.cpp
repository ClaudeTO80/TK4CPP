/**
 * @file DbTest.cpp
 * @brief GoogleTest suite for TK4CPP::DB, run against the SQLite3 driver of the Soci backend.
 * @details Every test uses a private in-memory database, so the tests do not touch the file system.
 */
#include <cstdint>
#include <string>
#include <variant>

#include <gtest/gtest.h>

#include "TK4CPP/DB/DB.h"

namespace DB = TK4CPP::DB;
using DB::ErrorCode;
using DB::IConnection;
using DB::Params;
using DB::Value;

namespace {

/** @brief Settings for a fresh, private in-memory SQLite database. */
DB::ConnectionSettings memorySettings() {
    return {"sqlite3", "db=:memory:"};
}

/**
 * @brief Opens an in-memory connection, failing the test if it cannot be opened.
 * @return The open connection (never null when the test passes).
 */
std::unique_ptr<IConnection> openMemory() {
    auto conn = DB::connect(memorySettings());
    EXPECT_TRUE(conn.has_value()) << (conn.has_value() ? "" : conn.error().message);
    return conn.has_value() ? std::move(*conn) : nullptr;
}

} // namespace

TEST(DbBackend, NameIsSoci) {
    EXPECT_EQ(DB::backend(), "soci");
}

TEST(DbBackend, ErrorCodeNamesAreStable) {
    EXPECT_EQ(DB::toString(ErrorCode::ConnectionFailed), "ConnectionFailed");
    EXPECT_EQ(DB::toString(ErrorCode::NotConnected), "NotConnected");
}

TEST(DbConnect, EmptyDriverIsInvalidArgument) {
    auto conn = DB::connect({"", "db=:memory:"});
    ASSERT_FALSE(conn.has_value());
    EXPECT_EQ(conn.error().code, ErrorCode::InvalidArgument);
}

TEST(DbConnect, UnknownDriverIsConnectionFailed) {
    auto conn = DB::connect({"no-such-driver", ""});
    ASSERT_FALSE(conn.has_value());
    EXPECT_EQ(conn.error().code, ErrorCode::ConnectionFailed);
}

TEST(DbConnect, MemoryDatabaseOpens) {
    auto conn = openMemory();
    ASSERT_NE(conn, nullptr);
    EXPECT_TRUE(conn->isOpen());
}

TEST(DbExecute, CreateAndInsertReturnAffectedRows) {
    auto conn = openMemory();
    ASSERT_NE(conn, nullptr);

    auto created = conn->execute("CREATE TABLE people (id INTEGER, name TEXT)");
    ASSERT_TRUE(created.has_value()) << created.error().message;

    auto inserted = conn->execute("INSERT INTO people VALUES (:id, :name)",
                                  {{"id", std::int64_t{1}}, {"name", std::string{"alpha"}}});
    ASSERT_TRUE(inserted.has_value()) << inserted.error().message;
    EXPECT_EQ(*inserted, 1);
}

TEST(DbQuery, ReturnsColumnsAndTypedValues) {
    auto conn = openMemory();
    ASSERT_NE(conn, nullptr);
    ASSERT_TRUE(conn->execute("CREATE TABLE t (i INTEGER, r REAL, s TEXT)").has_value());
    ASSERT_TRUE(conn->execute("INSERT INTO t VALUES (42, 2.5, 'hello')").has_value());

    auto rs = conn->query("SELECT i, r, s FROM t");
    ASSERT_TRUE(rs.has_value()) << rs.error().message;
    EXPECT_EQ(rs->columns, (std::vector<std::string>{"i", "r", "s"}));
    ASSERT_EQ(rs->rows.size(), 1U);

    const auto& row = rs->rows.front();
    ASSERT_EQ(row.size(), 3U);
    ASSERT_TRUE(std::holds_alternative<std::int64_t>(row[0]));
    EXPECT_EQ(std::get<std::int64_t>(row[0]), 42);
    ASSERT_TRUE(std::holds_alternative<double>(row[1]));
    EXPECT_DOUBLE_EQ(std::get<double>(row[1]), 2.5);
    ASSERT_TRUE(std::holds_alternative<std::string>(row[2]));
    EXPECT_EQ(std::get<std::string>(row[2]), "hello");
}

TEST(DbQuery, NullIsMonostate) {
    auto conn = openMemory();
    ASSERT_NE(conn, nullptr);
    ASSERT_TRUE(conn->execute("CREATE TABLE t (v TEXT)").has_value());
    ASSERT_TRUE(conn->execute("INSERT INTO t VALUES (:v)", {{"v", Value{}}}).has_value());

    auto rs = conn->query("SELECT v FROM t");
    ASSERT_TRUE(rs.has_value()) << rs.error().message;
    ASSERT_EQ(rs->rows.size(), 1U);
    EXPECT_TRUE(std::holds_alternative<std::monostate>(rs->rows.front().front()));
}

TEST(DbQuery, NamedParametersFilterRows) {
    auto conn = openMemory();
    ASSERT_NE(conn, nullptr);
    ASSERT_TRUE(conn->execute("CREATE TABLE t (id INTEGER, name TEXT)").has_value());
    for (std::int64_t id = 1; id <= 3; ++id) {
        ASSERT_TRUE(conn->execute("INSERT INTO t VALUES (:id, :name)",
                                  {{"id", id}, {"name", "n" + std::to_string(id)}})
                        .has_value());
    }

    auto rs = conn->query("SELECT name FROM t WHERE id = :id", {{"id", std::int64_t{2}}});
    ASSERT_TRUE(rs.has_value()) << rs.error().message;
    ASSERT_EQ(rs->rows.size(), 1U);
    EXPECT_EQ(std::get<std::string>(rs->rows.front().front()), "n2");
}

TEST(DbQuery, EmptyResultHasColumnsAndNoRows) {
    auto conn = openMemory();
    ASSERT_NE(conn, nullptr);
    ASSERT_TRUE(conn->execute("CREATE TABLE t (id INTEGER)").has_value());

    auto rs = conn->query("SELECT id FROM t");
    ASSERT_TRUE(rs.has_value()) << rs.error().message;
    EXPECT_EQ(rs->columns, (std::vector<std::string>{"id"}));
    EXPECT_TRUE(rs->rows.empty());
}

TEST(DbErrors, BadSqlIsQueryFailed) {
    auto conn = openMemory();
    ASSERT_NE(conn, nullptr);

    auto rs = conn->query("SELECT * FROM table_that_does_not_exist");
    ASSERT_FALSE(rs.has_value());
    EXPECT_EQ(rs.error().code, ErrorCode::QueryFailed);
    EXPECT_FALSE(rs.error().message.empty());
}

TEST(DbErrors, ClosedConnectionIsNotConnected) {
    auto conn = openMemory();
    ASSERT_NE(conn, nullptr);
    conn->close();
    EXPECT_FALSE(conn->isOpen());

    auto ex = conn->execute("SELECT 1");
    ASSERT_FALSE(ex.has_value());
    EXPECT_EQ(ex.error().code, ErrorCode::NotConnected);

    auto rs = conn->query("SELECT 1");
    ASSERT_FALSE(rs.has_value());
    EXPECT_EQ(rs.error().code, ErrorCode::NotConnected);
}

TEST(DbErrors, CloseTwiceIsHarmless) {
    auto conn = openMemory();
    ASSERT_NE(conn, nullptr);
    conn->close();
    EXPECT_NO_THROW(conn->close());
}

TEST(DbTransactions, RollbackDiscardsChanges) {
    auto conn = openMemory();
    ASSERT_NE(conn, nullptr);
    ASSERT_TRUE(conn->execute("CREATE TABLE t (id INTEGER)").has_value());

    ASSERT_TRUE(conn->beginTransaction().has_value());
    ASSERT_TRUE(conn->execute("INSERT INTO t VALUES (1)").has_value());
    ASSERT_TRUE(conn->rollback().has_value());

    auto rs = conn->query("SELECT id FROM t");
    ASSERT_TRUE(rs.has_value()) << rs.error().message;
    EXPECT_TRUE(rs->rows.empty());
}

TEST(DbTransactions, CommitKeepsChanges) {
    auto conn = openMemory();
    ASSERT_NE(conn, nullptr);
    ASSERT_TRUE(conn->execute("CREATE TABLE t (id INTEGER)").has_value());

    ASSERT_TRUE(conn->beginTransaction().has_value());
    ASSERT_TRUE(conn->execute("INSERT INTO t VALUES (1)").has_value());
    ASSERT_TRUE(conn->commit().has_value());

    auto rs = conn->query("SELECT id FROM t");
    ASSERT_TRUE(rs.has_value()) << rs.error().message;
    ASSERT_EQ(rs->rows.size(), 1U);
    EXPECT_EQ(std::get<std::int64_t>(rs->rows.front().front()), 1);
}

TEST(DbTransactions, CommitWithoutBeginIsTransactionFailed) {
    auto conn = openMemory();
    ASSERT_NE(conn, nullptr);

    auto r = conn->commit();
    ASSERT_FALSE(r.has_value());
    EXPECT_EQ(r.error().code, ErrorCode::TransactionFailed);
}

TEST(DbQuery, DateColumnsAreReturnedAsDocumentedText) {
    auto conn = openMemory();
    ASSERT_NE(conn, nullptr);
    ASSERT_TRUE(conn->execute("CREATE TABLE d (at DATETIME)").has_value());
    ASSERT_TRUE(conn->execute("INSERT INTO d VALUES ('2026-12-08 09:30:15')").has_value());
    auto rs = conn->query("SELECT at FROM d");
    ASSERT_TRUE(rs.has_value());
    ASSERT_EQ(rs->rows.size(), 1u);
    ASSERT_TRUE(std::holds_alternative<std::string>(rs->rows[0][0]));
    EXPECT_EQ(std::get<std::string>(rs->rows[0][0]), "2026-12-08 09:30:15");
}

namespace {

/** @brief Binary payload with NUL and high bytes, which text handling would corrupt. */
DB::Blob payload(std::initializer_list<unsigned> bytes) {
    DB::Blob b;
    for (unsigned v : bytes) {
        b.push_back(static_cast<std::byte>(v));
    }
    return b;
}

} // namespace

TEST(DbBlob, RoundTripKeepsEveryByte) {
    auto conn = openMemory();
    ASSERT_NE(conn, nullptr);
    ASSERT_TRUE(conn->execute("CREATE TABLE b (id INTEGER, data BLOB)").has_value());
    const DB::Blob data = payload({0x00, 0x01, 0x7f, 0x80, 0xff, 0x00});
    ASSERT_TRUE(conn->execute("INSERT INTO b VALUES (:id, :data)",
                              {{"id", std::int64_t{1}}, {"data", Value{data}}}).has_value());
    auto rs = conn->query("SELECT data FROM b WHERE id = :id", {{"id", std::int64_t{1}}});
    ASSERT_TRUE(rs.has_value());
    ASSERT_EQ(rs->rows.size(), 1u);
    ASSERT_TRUE(std::holds_alternative<DB::Blob>(rs->rows[0][0]));
    EXPECT_EQ(std::get<DB::Blob>(rs->rows[0][0]), data);
}

TEST(DbBlob, EmptyBlobAndNullAreDistinct) {
    auto conn = openMemory();
    ASSERT_NE(conn, nullptr);
    ASSERT_TRUE(conn->execute("CREATE TABLE b (id INTEGER, data BLOB)").has_value());
    ASSERT_TRUE(conn->execute("INSERT INTO b VALUES (1, :d)", {{"d", Value{DB::Blob{}}}}).has_value());
    ASSERT_TRUE(conn->execute("INSERT INTO b VALUES (2, :d)", {{"d", Value{std::monostate{}}}}).has_value());
    auto rs = conn->query("SELECT data FROM b ORDER BY id");
    ASSERT_TRUE(rs.has_value());
    ASSERT_EQ(rs->rows.size(), 2u);
    EXPECT_TRUE(std::holds_alternative<DB::Blob>(rs->rows[0][0]));
    EXPECT_TRUE(std::get<DB::Blob>(rs->rows[0][0]).empty());
    EXPECT_TRUE(std::holds_alternative<std::monostate>(rs->rows[1][0]));
}

TEST(DbBlob, CachedInsertReusesStatementWithNewContent) {
    auto conn = openMemory();
    ASSERT_NE(conn, nullptr);
    ASSERT_TRUE(conn->execute("CREATE TABLE b (id INTEGER, data BLOB)").has_value());
    const DB::Blob first = payload({0x01, 0x02});
    const DB::Blob second = payload({0xaa, 0x00, 0xbb, 0x00, 0xcc});
    ASSERT_TRUE(conn->execute("INSERT INTO b VALUES (:id, :d)",
                              {{"id", std::int64_t{1}}, {"d", Value{first}}}).has_value());
    ASSERT_TRUE(conn->execute("INSERT INTO b VALUES (:id, :d)",
                              {{"id", std::int64_t{2}}, {"d", Value{second}}}).has_value());
    auto rs = conn->query("SELECT data FROM b ORDER BY id");
    ASSERT_TRUE(rs.has_value());
    ASSERT_EQ(rs->rows.size(), 2u);
    EXPECT_EQ(std::get<DB::Blob>(rs->rows[0][0]), first);
    EXPECT_EQ(std::get<DB::Blob>(rs->rows[1][0]), second);
}
