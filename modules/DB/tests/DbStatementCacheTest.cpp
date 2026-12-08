/**
 * @file DbStatementCacheTest.cpp
 * @brief GoogleTest suite for the prepared-statement cache of the Soci backend.
 * @details The cache is internal: these tests check only observable results, namely that a statement
 *          reused with new values, new types, NULLs, many distinct SQL texts, errors or rollbacks always
 *          produces the same results as a fresh statement would.
 */
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <variant>

#include <unistd.h>

#include <gtest/gtest.h>

#include "TK4CPP/DB/DB.h"

namespace DB = TK4CPP::DB;
using DB::ErrorCode;
using DB::IConnection;
using DB::Params;
using DB::Value;

namespace {

/** @brief Opens a private in-memory SQLite database, failing the test if it cannot be opened. */
std::unique_ptr<IConnection> openMemory() {
    auto conn = DB::connect({"sqlite3", "db=:memory:"});
    EXPECT_TRUE(conn.has_value()) << (conn.has_value() ? "" : conn.error().message);
    return conn.has_value() ? std::move(*conn) : nullptr;
}

/**
 * @brief Reads an integer cell.
 * @return The integer, or -1 (after reporting a failure) if the cell is not an integer.
 */
std::int64_t asInt(const Value& cell) {
    if (!std::holds_alternative<std::int64_t>(cell)) {
        ADD_FAILURE() << "asInt: cell is not an integer";
        return -1;
    }
    return std::get<std::int64_t>(cell);
}

/**
 * @brief Returns the only integer cell of a query with one row and one column.
 * @return The integer, or -1 (after reporting a failure) if the result has another shape.
 */
std::int64_t scalarInt(IConnection& db, const std::string& sql, const Params& params = {}) {
    auto r = db.query(sql, params);
    if (!r || r->rows.size() != 1 || r->rows[0].size() != 1) {
        ADD_FAILURE() << "scalarInt: unexpected result shape for " << sql;
        return -1;
    }
    return asInt(r->rows[0][0]);
}

} // namespace

TEST(DbStatementCache, ReusedStatementBindsNewValues) {
    auto conn = openMemory();
    ASSERT_NE(conn, nullptr);
    ASSERT_TRUE(conn->execute("CREATE TABLE t (id INTEGER, name TEXT)").has_value());

    for (std::int64_t i = 0; i < 50; ++i) {
        auto r = conn->execute("INSERT INTO t VALUES (:id, :name)",
                               {{"id", i}, {"name", std::string("r") + std::to_string(i)}});
        ASSERT_TRUE(r.has_value()) << r.error().message;
        EXPECT_EQ(*r, 1);
    }

    EXPECT_EQ(scalarInt(*conn, "SELECT COUNT(*) FROM t"), 50);
    EXPECT_EQ(scalarInt(*conn, "SELECT SUM(id) FROM t"), 49 * 50 / 2);

    auto r = conn->query("SELECT name FROM t WHERE id = :id", {{"id", std::int64_t{37}}});
    ASSERT_TRUE(r.has_value()) << r.error().message;
    ASSERT_EQ(r->rows.size(), 1u);
    EXPECT_EQ(std::get<std::string>(r->rows[0][0]), "r37");
}

TEST(DbStatementCache, SameSqlWithChangedTypesKeepsEveryValue) {
    auto conn = openMemory();
    ASSERT_NE(conn, nullptr);
    ASSERT_TRUE(conn->execute("CREATE TABLE t (v)").has_value());

    const Params values[] = {
        {{"v", Value{std::int64_t{1}}}},
        {{"v", Value{std::string("x")}}},
        {{"v", Value{std::monostate{}}}},
        {{"v", Value{2.5}}},
        {{"v", Value{std::int64_t{3}}}},
    };
    for (const auto& p : values) {
        ASSERT_TRUE(conn->execute("INSERT INTO t VALUES (:v)", p).has_value());
    }

    auto r = conn->query("SELECT v FROM t ORDER BY rowid");
    ASSERT_TRUE(r.has_value()) << r.error().message;
    ASSERT_EQ(r->rows.size(), 5u);
    EXPECT_EQ(std::get<std::int64_t>(r->rows[0][0]), 1);
    EXPECT_EQ(std::get<std::string>(r->rows[1][0]), "x");
    EXPECT_TRUE(std::holds_alternative<std::monostate>(r->rows[2][0]));
    EXPECT_DOUBLE_EQ(std::get<double>(r->rows[3][0]), 2.5);
    EXPECT_EQ(std::get<std::int64_t>(r->rows[4][0]), 3);
}

TEST(DbStatementCache, RepeatedNullsStayNull) {
    auto conn = openMemory();
    ASSERT_NE(conn, nullptr);
    ASSERT_TRUE(conn->execute("CREATE TABLE t (v)").has_value());

    for (int i = 0; i < 3; ++i) {
        ASSERT_TRUE(conn->execute("INSERT INTO t VALUES (:v)", {{"v", Value{std::monostate{}}}}).has_value());
    }
    EXPECT_EQ(scalarInt(*conn, "SELECT COUNT(*) FROM t WHERE v IS NULL"), 3);
}

TEST(DbStatementCache, QueryAndExecuteWithSameSqlAreIndependent) {
    auto conn = openMemory();
    ASSERT_NE(conn, nullptr);
    ASSERT_TRUE(conn->execute("CREATE TABLE t (id INTEGER)").has_value());
    ASSERT_TRUE(conn->execute("INSERT INTO t VALUES (1), (2), (3)").has_value());

    const std::string sql = "SELECT id FROM t WHERE id >= :min";
    for (int round = 0; round < 3; ++round) {
        auto q = conn->query(sql, {{"min", std::int64_t{2}}});
        ASSERT_TRUE(q.has_value()) << q.error().message;
        EXPECT_EQ(q->rows.size(), round < 2 ? 2u : 1u);  // ids 1 and 2 are deleted in rounds 0 and 1
        auto e = conn->execute("DELETE FROM t WHERE id = :id", {{"id", std::int64_t{round + 1}}});
        ASSERT_TRUE(e.has_value()) << e.error().message;
        EXPECT_EQ(*e, 1);
    }
    EXPECT_EQ(scalarInt(*conn, "SELECT COUNT(*) FROM t"), 0);
}

TEST(DbStatementCache, MoreDistinctStatementsThanTheCacheHoldsStillWork) {
    auto conn = openMemory();
    ASSERT_NE(conn, nullptr);
    // 200 distinct SQL texts exceed the cache capacity, so the cache is emptied and refilled.
    for (std::int64_t k = 0; k < 200; ++k) {
        const std::string sql = "SELECT :x + " + std::to_string(k);
        auto r = conn->query(sql, {{"x", std::int64_t{1}}});
        ASSERT_TRUE(r.has_value()) << r.error().message;
        ASSERT_EQ(r->rows.size(), 1u);
        EXPECT_EQ(asInt(r->rows[0][0]), 1 + k);
    }
    // The first statements are prepared again after the cache was emptied.
    EXPECT_EQ(scalarInt(*conn, "SELECT :x + 0", {{"x", std::int64_t{7}}}), 7);
}

TEST(DbStatementCache, StatementStillWorksAfterAnError) {
    auto conn = openMemory();
    ASSERT_NE(conn, nullptr);
    const std::string sql = "SELECT x FROM later WHERE a = :a";

    auto failed = conn->query(sql, {{"a", std::int64_t{1}}});
    ASSERT_FALSE(failed.has_value());
    EXPECT_EQ(failed.error().code, ErrorCode::QueryFailed);

    ASSERT_TRUE(conn->execute("CREATE TABLE later (x INTEGER, a INTEGER)").has_value());
    ASSERT_TRUE(conn->execute("INSERT INTO later VALUES (42, 1)").has_value());
    auto ok = conn->query(sql, {{"a", std::int64_t{1}}});
    ASSERT_TRUE(ok.has_value()) << ok.error().message;
    ASSERT_EQ(ok->rows.size(), 1u);
    EXPECT_EQ(std::get<std::int64_t>(ok->rows[0][0]), 42);
}

TEST(DbStatementCache, CachedInsertIsCorrectAcrossRollbackAndCommit) {
    auto conn = openMemory();
    ASSERT_NE(conn, nullptr);
    ASSERT_TRUE(conn->execute("CREATE TABLE t (id INTEGER)").has_value());
    const std::string sql = "INSERT INTO t VALUES (:id)";

    ASSERT_TRUE(conn->beginTransaction().has_value());
    for (std::int64_t i = 0; i < 3; ++i) {
        ASSERT_TRUE(conn->execute(sql, {{"id", i}}).has_value());
    }
    ASSERT_TRUE(conn->rollback().has_value());
    EXPECT_EQ(scalarInt(*conn, "SELECT COUNT(*) FROM t"), 0);

    ASSERT_TRUE(conn->beginTransaction().has_value());
    for (std::int64_t i = 0; i < 2; ++i) {
        ASSERT_TRUE(conn->execute(sql, {{"id", i}}).has_value());
    }
    ASSERT_TRUE(conn->commit().has_value());
    EXPECT_EQ(scalarInt(*conn, "SELECT COUNT(*) FROM t"), 2);
}

TEST(DbStatementCache, UntypedColumnsAndExpressionsKeepTheirSqliteType) {
    auto conn = openMemory();
    ASSERT_NE(conn, nullptr);
    // Expressions and aliases have no declared type; the backend must still return SQLite's own type.
    auto r = conn->query("SELECT 1 AS a, 2.5 AS b, 'x' AS c, NULL AS d, 7 + 1 AS e");
    ASSERT_TRUE(r.has_value()) << r.error().message;
    ASSERT_EQ(r->rows.size(), 1u);
    const auto& row = r->rows[0];
    ASSERT_EQ(row.size(), 5u);
    EXPECT_EQ(std::get<std::int64_t>(row[0]), 1);
    EXPECT_DOUBLE_EQ(std::get<double>(row[1]), 2.5);
    EXPECT_EQ(std::get<std::string>(row[2]), "x");
    EXPECT_TRUE(std::holds_alternative<std::monostate>(row[3]));
    EXPECT_EQ(std::get<std::int64_t>(row[4]), 8);
}

TEST(DbStatementCache, SchemaChangeUnderCachedQueryReturnsTheNewType) {
    auto conn = openMemory();
    ASSERT_NE(conn, nullptr);
    ASSERT_TRUE(conn->execute("CREATE TABLE t (v INTEGER)").has_value());
    ASSERT_TRUE(conn->execute("INSERT INTO t VALUES (1)").has_value());
    ASSERT_TRUE(conn->query("SELECT v FROM t WHERE 1 = 1").has_value());  // now cached

    // Same SQL text, but the column is now TEXT: the cached statement must not keep the old type.
    ASSERT_TRUE(conn->execute("DROP TABLE t").has_value());
    ASSERT_TRUE(conn->execute("CREATE TABLE t (v TEXT)").has_value());
    ASSERT_TRUE(conn->execute("INSERT INTO t VALUES ('abc')").has_value());

    auto rs = conn->query("SELECT v FROM t WHERE 1 = 1");
    ASSERT_TRUE(rs.has_value());
    ASSERT_EQ(rs->rows.size(), 1u);
    ASSERT_TRUE(std::holds_alternative<std::string>(rs->rows[0][0]))
        << "a TEXT value was returned as another type (stale cached column type)";
    EXPECT_EQ(std::get<std::string>(rs->rows[0][0]), "abc");
}

TEST(DbStatementCache, MissingParameterIsQueryFailedAndNothingIsRun) {
    auto conn = openMemory();
    ASSERT_NE(conn, nullptr);
    ASSERT_TRUE(conn->execute("CREATE TABLE t (v INTEGER)").has_value());

    auto ins = conn->execute("INSERT INTO t (v) VALUES (:v)");  // no value for :v
    ASSERT_FALSE(ins.has_value());
    EXPECT_EQ(ins.error().code, ErrorCode::QueryFailed);
    EXPECT_NE(ins.error().message.find(":v"), std::string::npos) << ins.error().message;

    auto rs = conn->query("SELECT :a AS a");  // no value for :a: must not silently become NULL
    ASSERT_FALSE(rs.has_value());
    EXPECT_EQ(rs.error().code, ErrorCode::QueryFailed);

    auto count = conn->query("SELECT COUNT(*) AS n FROM t");
    ASSERT_TRUE(count.has_value());
    EXPECT_EQ(std::get<std::int64_t>(count->rows[0][0]), 0);
}

TEST(DbStatementCache, MissingParameterDoesNotPoisonTheCache) {
    auto conn = openMemory();
    ASSERT_NE(conn, nullptr);
    ASSERT_TRUE(conn->execute("CREATE TABLE t (v INTEGER)").has_value());
    EXPECT_FALSE(conn->execute("INSERT INTO t (v) VALUES (:v)").has_value());
    // The same SQL with the right parameter must work afterwards.
    auto ok = conn->execute("INSERT INTO t (v) VALUES (:v)", {{"v", std::int64_t{5}}});
    ASSERT_TRUE(ok.has_value());
    EXPECT_EQ(*ok, 1);
}

TEST(DbStatementCache, SchemaChangeFromAnotherConnectionIsSeen) {
    const auto path = std::filesystem::temp_directory_path() /
                      ("tk4cpp_db_schema_" + std::to_string(std::hash<std::string>{}(std::to_string(::getpid()))) + ".db");
    std::filesystem::remove(path);
    const std::string settings = "db=" + path.string();
    auto a = DB::connect({"sqlite3", settings});
    auto b = DB::connect({"sqlite3", settings});
    ASSERT_TRUE(a.has_value() && b.has_value());

    ASSERT_TRUE((*a)->execute("CREATE TABLE t (v INTEGER)").has_value());
    ASSERT_TRUE((*a)->execute("INSERT INTO t VALUES (1)").has_value());
    ASSERT_TRUE((*a)->query("SELECT v FROM t WHERE 1 = 1").has_value());  // cached on connection a

    // Connection b changes the schema; connection a must not keep the old column type.
    ASSERT_TRUE((*b)->execute("DROP TABLE t").has_value());
    ASSERT_TRUE((*b)->execute("CREATE TABLE t (v TEXT)").has_value());
    ASSERT_TRUE((*b)->execute("INSERT INTO t VALUES ('abc')").has_value());

    auto rs = (*a)->query("SELECT v FROM t WHERE 1 = 1");
    ASSERT_TRUE(rs.has_value());
    ASSERT_EQ(rs->rows.size(), 1u);
    EXPECT_EQ(std::get<std::string>(rs->rows[0][0]), "abc");

    a->reset();
    b->reset();
    std::filesystem::remove(path);
}

TEST(DbStatementCache, ColumnAddedByAnotherConnectionIsReturnedByCachedSelectStar) {
    const auto path = std::filesystem::temp_directory_path() /
                      ("tk4cpp_db_addcol_" + std::to_string(::getpid()) + ".db");
    std::filesystem::remove(path);
    const std::string settings = "db=" + path.string();
    auto a = DB::connect({"sqlite3", settings});
    auto b = DB::connect({"sqlite3", settings});
    ASSERT_TRUE(a.has_value() && b.has_value());

    ASSERT_TRUE((*a)->execute("CREATE TABLE t (v INTEGER)").has_value());
    ASSERT_TRUE((*a)->execute("INSERT INTO t VALUES (1)").has_value());
    ASSERT_TRUE((*a)->query("SELECT * FROM t").has_value());  // cached on connection a

    ASSERT_TRUE((*b)->execute("ALTER TABLE t ADD COLUMN w TEXT").has_value());
    ASSERT_TRUE((*b)->execute("INSERT INTO t (v, w) VALUES (2, 'two')").has_value());

    auto rs = (*a)->query("SELECT * FROM t ORDER BY v");
    ASSERT_TRUE(rs.has_value());
    ASSERT_EQ(rs->columns.size(), 2u) << "the column added by another connection is missing";
    ASSERT_EQ(rs->rows.size(), 2u);
    ASSERT_EQ(rs->rows[1].size(), 2u);
    EXPECT_EQ(std::get<std::string>(rs->rows[1][1]), "two");

    a->reset();
    b->reset();
    std::filesystem::remove(path);
}
