/**
 * @file ExprAccess.h
 * @brief Private access to the state of Expr and Column, and identifier helpers shared by the query builder.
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
     * @param pieces The SQL text, values and subqueries of the condition.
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
 * @brief Friend of Column: creates expression columns (aggregates) and reads their internal state.
 */
struct ColumnAccess {
    /**
     * @brief Builds a column whose SQL text is an expression, such as `SUM("o"."total")`.
     * @param sql   The SQL text, already quoted.
     * @param error Error message, if the expression is invalid.
     * @return The new column.
     */
    static Column expression(std::string sql, std::optional<std::string> error) {
        return Column(Column::ExpressionTag{}, std::move(sql), std::move(error));
    }

    /** @brief Error of a column, if any. */
    static const std::optional<std::string>& error(const Column& c) { return c.error_; }

    /** @brief SELECT-list alias of a column, if any. */
    static const std::optional<std::string>& alias(const Column& c) { return c.alias_; }

    /**
     * @brief SQL text that refers to a column or expression.
     * @param c The column.
     * @return The expression as is, or the quoted, table-qualified column name.
     */
    static std::string ref(const Column& c) {
        if (c.expression_) {
            return *c.expression_;
        }
        std::string out;
        if (c.table_) {
            out = quoteIdentifier(*c.table_) + ".";
        }
        return out + quoteIdentifier(c.name_);
    }
};

} // namespace TK4CPP::DB::detail
