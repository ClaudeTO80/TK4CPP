/**
 * @file RecordIO.cpp
 * @brief Implementation of the database helpers in RecordIO.h.
 */
#include "TK4CPP/DB/RecordIO.h"

#include <utility>

#include "TK4CPP/DB/Transaction.h"

namespace TK4CPP::DB {

// ---------------------------------------------------------------- database

Result<std::size_t> insertRecords(IConnection& conn, const Table& table, const std::vector<Record>& records) {
    if (records.empty()) {
        return std::size_t{0};
    }
    auto result = transaction(conn, [&]() -> Result<void> {
        for (const Record& record : records) {
            auto inserted = execute(conn, table.insert().values(record));
            if (!inserted) {
                return std::unexpected(inserted.error());
            }
        }
        return {};
    });
    if (!result) {
        return std::unexpected(result.error());
    }
    return records.size();
}

Result<std::vector<Record>> selectRecords(IConnection& conn, const Select& statement) {
    auto result = query(conn, statement);
    if (!result) {
        return std::unexpected(result.error());
    }
    return toRecords(*result);
}

} // namespace TK4CPP::DB
