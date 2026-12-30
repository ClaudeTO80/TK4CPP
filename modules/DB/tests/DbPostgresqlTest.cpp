/**
 * @file DbPostgresqlTest.cpp
 * @brief GoogleTest suite for TK4CPP::DB with the PostgreSQL driver of the Soci backend.
 * @details Needs a running PostgreSQL server. Its connection string is read from the environment variable
 *          TK4CPP_TEST_POSTGRESQL, for example `host=/var/run/postgresql dbname=tk4cpp_test`. When the variable
 *          is not set, or the PostgreSQL driver is not built (TK4CPP_DB_POSTGRESQL=OFF), every test is skipped.
 *          Each test uses its own connection and TEMP tables, which exist only for that connection.
 */
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <string>
#include <variant>

#include <gtest/gtest.h>

#include "TK4CPP/DB/DB.h"
#include "TK4CPP/DB/Features.h"

/** @brief Skips the calling test when no PostgreSQL test server is configured. */
#define SKIP_WITHOUT_POSTGRESQL()                                                                         \
    if (connectionString().empty())                                                                       \
    GTEST_SKIP() << "set TK4CPP_TEST_POSTGRESQL to a PostgreSQL connection string (TK4CPP_DB_POSTGRESQL=ON)"

namespace DB = TK4CPP::DB;
using DB::ErrorCode;
using DB::IConnection;
using DB::Params;

namespace {

/**
 * @brief The connection string of the test server.
 * @return The value of TK4CPP_TEST_POSTGRESQL, or an empty string when the PostgreSQL driver is not built or
 *         the variable is not set.
 */
std::string connectionString() {
#if !TK4CPP_DB_HAS_POSTGRESQL
    return {};
#else
    const char* env = std::getenv("TK4CPP_TEST_POSTGRESQL");
    return env ? std::string(env) : std::string{};
#endif
}

/**
 * @brief Opens a connection to the test server, failing the test if it cannot be opened.
 * @return The open connection (never null when the test passes).
 */
std::unique_ptr<IConnection> openPostgresql() {
    auto conn = DB::connect({"postgresql", connectionString()});
    EXPECT_TRUE(conn.has_value()) << (conn.has_value() ? "" : conn.error().message);
    return conn.has_value() ? std::move(*conn) : nullptr;
}

} // namespace

TEST(DbPostgresql, ConnectsWithDriverName) {
    SKIP_WITHOUT_POSTGRESQL();
    auto conn = openPostgresql();
    ASSERT_NE(conn, nullptr);
    EXPECT_TRUE(conn->isOpen());
}

TEST(DbPostgresql, ReturnsTypedValuesAndNull) {
    SKIP_WITHOUT_POSTGRESQL();
    auto conn = openPostgresql();
    ASSERT_NE(conn, nullptr);
    ASSERT_TRUE(conn->execute("CREATE TEMP TABLE t (i BIGINT, r DOUBLE PRECISION, s TEXT, n TEXT)").has_value());
    ASSERT_TRUE(conn->execute("INSERT INTO t (i, r, s, n) VALUES (:i, :r, :s, NULL)",
                              {{"i", std::int64_t{42}}, {"r", 2.5}, {"s", std::string{"hello"}}})
                    .has_value());

    auto rs = conn->query("SELECT i, r, s, n FROM t");
    ASSERT_TRUE(rs.has_value()) << rs.error().message;
    ASSERT_EQ(rs->rows.size(), 1U);
    const auto& row = rs->rows.front();
    ASSERT_EQ(row.size(), 4U);
    ASSERT_TRUE(std::holds_alternative<std::int64_t>(row[0]));
    EXPECT_EQ(std::get<std::int64_t>(row[0]), 42);
    ASSERT_TRUE(std::holds_alternative<double>(row[1]));
    EXPECT_DOUBLE_EQ(std::get<double>(row[1]), 2.5);
    ASSERT_TRUE(std::holds_alternative<std::string>(row[2]));
    EXPECT_EQ(std::get<std::string>(row[2]), "hello");
    EXPECT_TRUE(std::holds_alternative<std::monostate>(row[3]));
}

TEST(DbPostgresql, CastAndQuotedColonAreNotPlaceholders) {
    SKIP_WITHOUT_POSTGRESQL();
    auto conn = openPostgresql();
    ASSERT_NE(conn, nullptr);
    // ':v' is a placeholder, '::text' is a cast and ':not_a_param' is inside a string literal.
    auto rs = conn->query("SELECT CAST(:v AS TEXT) || ':not_a_param' AS x, 1::int AS y",
                          {{"v", std::string{"abc"}}});
    ASSERT_TRUE(rs.has_value()) << rs.error().message;
    ASSERT_EQ(rs->rows.size(), 1U);
    EXPECT_EQ(std::get<std::string>(rs->rows.front()[0]), "abc:not_a_param");
}

TEST(DbPostgresql, MissingParameterIsRejectedBeforeRunning) {
    SKIP_WITHOUT_POSTGRESQL();
    auto conn = openPostgresql();
    ASSERT_NE(conn, nullptr);
    ASSERT_TRUE(conn->execute("CREATE TEMP TABLE t (i BIGINT)").has_value());

    auto inserted = conn->execute("INSERT INTO t (i) VALUES (:missing)");
    ASSERT_FALSE(inserted.has_value());
    EXPECT_EQ(inserted.error().code, ErrorCode::QueryFailed);
    EXPECT_NE(inserted.error().message.find(":missing"), std::string::npos) << inserted.error().message;

    auto rs = conn->query("SELECT COUNT(*) FROM t");
    ASSERT_TRUE(rs.has_value()) << rs.error().message;
    EXPECT_EQ(std::get<std::int64_t>(rs->rows.front()[0]), 0);
}

TEST(DbPostgresql, RollbackDiscardsChanges) {
    SKIP_WITHOUT_POSTGRESQL();
    auto conn = openPostgresql();
    ASSERT_NE(conn, nullptr);
    ASSERT_TRUE(conn->execute("CREATE TEMP TABLE t (i BIGINT)").has_value());

    ASSERT_TRUE(conn->beginTransaction().has_value());
    ASSERT_TRUE(conn->execute("INSERT INTO t (i) VALUES (:i)", {{"i", std::int64_t{7}}}).has_value());
    ASSERT_TRUE(conn->rollback().has_value());

    auto rs = conn->query("SELECT COUNT(*) FROM t");
    ASSERT_TRUE(rs.has_value()) << rs.error().message;
    EXPECT_EQ(std::get<std::int64_t>(rs->rows.front()[0]), 0);
}

TEST(DbPostgresql, SyntaxErrorIsQueryFailed) {
    SKIP_WITHOUT_POSTGRESQL();
    auto conn = openPostgresql();
    ASSERT_NE(conn, nullptr);
    auto rs = conn->query("SELEC 1");
    ASSERT_FALSE(rs.has_value());
    EXPECT_EQ(rs.error().code, ErrorCode::QueryFailed);
}
