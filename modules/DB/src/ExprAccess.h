/**
 * @file ExprAccess.h
 * @brief Private access to the state of Expr, and identifier helpers shared by the query builder.
 * @details Not installed. Only the .cpp files of the DB module include this header.
 */
#pragma once

#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "TK4CPP/DB/Expr.h"

namespace TK4CPP::DB::detail {

/**
 * @brief Friend of Expr: creates expressions and reads their pieces and error.
 */
struct ExprAccess {
    /**
     * @brief Builds an Expr from its pieces and an optional error.
     * @param pieces The SQL text and values of the condition.
     * @param error  Error message, if the condition is invalid.
     * @return The new expression.
     */
    static Expr make(std::vector<ExprPiece> pieces, std::optional<std::string> error) {
        Expr e;
        e.pieces_ = std::move(pieces);
        e.error_ = std::move(error);
        return e;
    }

    /** @brief Pieces of an expression, in SQL order. */
    static const std::vector<ExprPiece>& pieces(const Expr& e) { return e.pieces_; }

    /** @brief Error of an expression, if any. */
    static const std::optional<std::string>& error(const Expr& e) { return e.error_; }
};

/**
 * @brief Quoted, table-qualified reference to a column.
 * @param column The column; the table part is omitted when the column is not qualified.
 * @return Text such as `"users"."age"` or `"age"`.
 */
inline std::string columnRef(const Column& column) {
    std::string out;
    if (column.table()) {
        out = quoteIdentifier(*column.table()) + ".";
    }
    return out + quoteIdentifier(column.name());
}

} // namespace TK4CPP::DB::detail
