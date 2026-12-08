/**
 * @file DbTransactionTest.cpp
 * @brief GoogleTest suite for the Transaction RAII guard and the transaction() helper.
 * @details Each test uses a private in-memory SQLite database.
 */
#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <variant>

#include <gtest/gtest.h>

#include "TK4CPP/DB/DB.h"
#include "TK4CPP/DB/Transaction.h"

namespace DB = TK4CPP::DB;
using DB::ErrorCode;
using DB::IConnection;
using DB::Transaction;

namespace {

/** @brief Opens a private in-memory database with one table `t(v INTEGER)`. */
std::unique_ptr<IConnection> openWithTable() {
    auto conn = DB::connect({"sqlite3", "db=:memory:"});
    EXPECT_TRUE(conn.has_value());
    if (!conn) {
        return nullptr;
    }
    auto created = (*conn)->execute("CREATE TABLE t (v INTEGER)");
    EXPECT_TRUE(created.has_value());
    return std::move(*conn);
}

/** @brief Inserts one row with value @p v; returns whether the insert succeeded. */
bool insertRow(IConnection& conn, std::int64_t v) {
    return conn.execute("INSERT INTO t (v) VALUES (:v)", {{"v", v}}).has_value();
}

/** @brief Number of rows in table t. */
std::int64_t countRows(IConnection& conn) {
    auto rs = conn.query("SELECT COUNT(*) AS n FROM t");
    EXPECT_TRUE(rs.has_value());
    if (!rs || rs->rows.empty()) {
        return -1;
    }
    return std::get<std::int64_t>(rs->rows[0][0]);
}

} // namespace

TEST(DbTransactionGuard, CommitKeepsChanges) {
    auto conn = openWithTable();
    ASSERT_NE(conn, nullptr);

    auto tx = Transaction::begin(*conn);
    ASSERT_TRUE(tx.has_value());
    EXPECT_TRUE(tx->active());
    EXPECT_TRUE(insertRow(*conn, 1));
    ASSERT_TRUE(tx->commit().has_value());
    EXPECT_FALSE(tx->active());
    EXPECT_EQ(countRows(*conn), 1);
}

TEST(DbTransactionGuard, DestructorRollsBackWhenNotCommitted) {
    auto conn = openWithTable();
    ASSERT_NE(conn, nullptr);
    {
        auto tx = Transaction::begin(*conn);
        ASSERT_TRUE(tx.has_value());
        EXPECT_TRUE(insertRow(*conn, 1));
    }  // no commit: the guard rolls back here
    EXPECT_EQ(countRows(*conn), 0);
    // The connection is usable again, so a new transaction can start.
    EXPECT_TRUE(Transaction::begin(*conn).has_value());
}

TEST(DbTransactionGuard, ExplicitRollbackDiscardsChanges) {
    auto conn = openWithTable();
    ASSERT_NE(conn, nullptr);
    auto tx = Transaction::begin(*conn);
    ASSERT_TRUE(tx.has_value());
    EXPECT_TRUE(insertRow(*conn, 1));
    ASSERT_TRUE(tx->rollback().has_value());
    EXPECT_FALSE(tx->active());
    EXPECT_EQ(countRows(*conn), 0);
}

TEST(DbTransactionGuard, SecondCommitIsTransactionFailed) {
    auto conn = openWithTable();
    ASSERT_NE(conn, nullptr);
    auto tx = Transaction::begin(*conn);
    ASSERT_TRUE(tx.has_value());
    ASSERT_TRUE(tx->commit().has_value());

    auto again = tx->commit();
    ASSERT_FALSE(again.has_value());
    EXPECT_EQ(again.error().code, ErrorCode::TransactionFailed);
}

TEST(DbTransactionGuard, CommitAfterRollbackIsTransactionFailed) {
    auto conn = openWithTable();
    ASSERT_NE(conn, nullptr);
    auto tx = Transaction::begin(*conn);
    ASSERT_TRUE(tx.has_value());
    ASSERT_TRUE(tx->rollback().has_value());

    auto r = tx->commit();
    ASSERT_FALSE(r.has_value());
    EXPECT_EQ(r.error().code, ErrorCode::TransactionFailed);
}

TEST(DbTransactionGuard, NestedBeginIsRejectedAndOuterStillWorks) {
    auto conn = openWithTable();
    ASSERT_NE(conn, nullptr);
    auto outer = Transaction::begin(*conn);
    ASSERT_TRUE(outer.has_value());

    auto inner = Transaction::begin(*conn);
    ASSERT_FALSE(inner.has_value());
    EXPECT_EQ(inner.error().code, ErrorCode::TransactionFailed);

    EXPECT_TRUE(insertRow(*conn, 1));
    ASSERT_TRUE(outer->commit().has_value());
    EXPECT_EQ(countRows(*conn), 1);
}

TEST(DbTransactionGuard, BeginOnClosedConnectionIsNotConnected) {
    auto conn = openWithTable();
    ASSERT_NE(conn, nullptr);
    conn->close();
    auto tx = Transaction::begin(*conn);
    ASSERT_FALSE(tx.has_value());
    EXPECT_EQ(tx.error().code, ErrorCode::NotConnected);
}

TEST(DbTransactionGuard, MovedFromGuardDoesNotRollBack) {
    auto conn = openWithTable();
    ASSERT_NE(conn, nullptr);
    std::optional<Transaction> kept;
    {
        auto tx = Transaction::begin(*conn);
        ASSERT_TRUE(tx.has_value());
        EXPECT_TRUE(insertRow(*conn, 1));
        kept = std::move(*tx);
        EXPECT_FALSE(tx->active());
    }  // the moved-from guard must not roll back the transaction it gave away
    ASSERT_TRUE(kept.has_value());
    EXPECT_TRUE(kept->active());
    ASSERT_TRUE(kept->commit().has_value());
    EXPECT_EQ(countRows(*conn), 1);
}

TEST(DbTransactionHelper, SuccessfulWorkIsCommitted) {
    auto conn = openWithTable();
    ASSERT_NE(conn, nullptr);
    auto r = DB::transaction(*conn, [&]() -> DB::Result<void> {
        if (!insertRow(*conn, 1)) {
            return std::unexpected(DB::Error{ErrorCode::QueryFailed, "insert"});
        }
        return {};
    });
    ASSERT_TRUE(r.has_value());
    EXPECT_EQ(countRows(*conn), 1);
}

TEST(DbTransactionHelper, FailingWorkIsRolledBackAndErrorReturned) {
    auto conn = openWithTable();
    ASSERT_NE(conn, nullptr);
    auto r = DB::transaction(*conn, [&]() -> DB::Result<void> {
        EXPECT_TRUE(insertRow(*conn, 1));
        return std::unexpected(DB::Error{ErrorCode::QueryFailed, "step 2 failed"});
    });
    ASSERT_FALSE(r.has_value());
    EXPECT_EQ(r.error().message, "step 2 failed");
    EXPECT_EQ(countRows(*conn), 0);
}

TEST(DbTransactionHelper, ThrowingWorkIsRolledBackAndRethrown) {
    auto conn = openWithTable();
    ASSERT_NE(conn, nullptr);
    EXPECT_THROW(
        (void)DB::transaction(*conn, [&]() -> DB::Result<void> {
            EXPECT_TRUE(insertRow(*conn, 1));
            throw std::runtime_error("boom");
        }),
        std::runtime_error);
    EXPECT_EQ(countRows(*conn), 0);
}

TEST(DbTransactionHelper, BeginFailureIsReturnedWithoutRunningWork) {
    auto conn = openWithTable();
    ASSERT_NE(conn, nullptr);
    conn->close();
    bool ran = false;
    auto r = DB::transaction(*conn, [&]() -> DB::Result<void> {
        ran = true;
        return {};
    });
    EXPECT_FALSE(ran);
    ASSERT_FALSE(r.has_value());
    EXPECT_EQ(r.error().code, ErrorCode::NotConnected);
}
