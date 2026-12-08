/**
 * @file Transaction.cpp
 * @brief Implementation of the Transaction RAII guard.
 */
#include "TK4CPP/DB/Transaction.h"

#include <utility>

namespace TK4CPP::DB {

Result<Transaction> Transaction::begin(IConnection& conn) {
    auto started = conn.beginTransaction();
    if (!started) {
        return std::unexpected(started.error());
    }
    return Transaction(conn);
}

Transaction::Transaction(IConnection& conn) noexcept : conn_(&conn) {}

Transaction::Transaction(Transaction&& other) noexcept : conn_(std::exchange(other.conn_, nullptr)) {}

Transaction& Transaction::operator=(Transaction&& other) noexcept {
    if (this != &other) {
        rollbackIfActive();
        conn_ = std::exchange(other.conn_, nullptr);
    }
    return *this;
}

Transaction::~Transaction() {
    rollbackIfActive();
}

Result<void> Transaction::commit() {
    if (!conn_) {
        return std::unexpected(Error{ErrorCode::TransactionFailed, "no active transaction"});
    }
    auto done = conn_->commit();
    if (done) {
        conn_ = nullptr;
    }
    return done;
}

Result<void> Transaction::rollback() {
    if (!conn_) {
        return std::unexpected(Error{ErrorCode::TransactionFailed, "no active transaction"});
    }
    auto done = conn_->rollback();
    if (done) {
        conn_ = nullptr;
    }
    return done;
}

void Transaction::rollbackIfActive() noexcept {
    if (conn_) {
        (void)conn_->rollback();  // best effort: the destructor must not throw
        conn_ = nullptr;
    }
}

} // namespace TK4CPP::DB
