/**
 * @file Expr.cpp
 * @brief Implementation of the conditions, columns, aggregates and subqueries of the TK4CPP::DB query builder.
 * @details A condition is a sequence of pieces: SQL text, values and subqueries. Values are not rendered
 *          here; the query renderer turns each value into a named parameter and each subquery into SQL.
 */
#include "TK4CPP/DB/Expr.h"

#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "ExprAccess.h"
#include "TK4CPP/DB/Query.h"

namespace TK4CPP::DB {

namespace {

/**
 * @brief Builds an invalid expression carrying an error message.
 * @param message Description of the mistake.
 * @return The invalid expression.
 */
Expr fail(std::string message) {
    return detail::ExprAccess::make({}, std::optional<std::string>(std::move(message)));
}

/**
 * @brief SQL spelling of a comparison operator.
 * @param op The operator.
 * @return The SQL operator text.
 */
std::string_view opSql(detail::CompareOp op) {
    switch (op) {
    case detail::CompareOp::Equal:        return "=";
    case detail::CompareOp::NotEqual:     return "<>";
    case detail::CompareOp::Less:         return "<";
    case detail::CompareOp::LessEqual:    return "<=";
    case detail::CompareOp::Greater:      return ">";
    case detail::CompareOp::GreaterEqual: return ">=";
    }
    return "=";
}

/**
 * @brief Checks the operands of a boolean operator.
 * @param lhs Left operand.
 * @param rhs Right operand.
 * @return The error message, or nothing if both operands are usable.
 */
std::optional<std::string> checkOperands(const Expr& lhs, const Expr& rhs) {
    if (detail::ExprAccess::error(lhs)) {
        return detail::ExprAccess::error(lhs);
    }
    if (detail::ExprAccess::error(rhs)) {
        return detail::ExprAccess::error(rhs);
    }
    if (detail::ExprAccess::pieces(lhs).empty() || detail::ExprAccess::pieces(rhs).empty()) {
        return std::optional<std::string>(std::string("empty condition used in a boolean operator"));
    }
    return std::nullopt;
}

/**
 * @brief Joins two conditions with a binary SQL operator, parenthesised.
 * @param lhs Left condition.
 * @param op  SQL operator, such as "AND" or "OR".
 * @param rhs Right condition.
 * @return The combined condition.
 */
Expr joinBoolean(const Expr& lhs, std::string_view op, const Expr& rhs) {
    if (auto err = checkOperands(lhs, rhs)) {
        return detail::ExprAccess::make({}, err);
    }
    std::vector<detail::ExprPiece> out;
    out.emplace_back(std::string("("));
    const auto& l = detail::ExprAccess::pieces(lhs);
    out.insert(out.end(), l.begin(), l.end());
    out.emplace_back(std::string(" ") + std::string(op) + " ");
    const auto& r = detail::ExprAccess::pieces(rhs);
    out.insert(out.end(), r.begin(), r.end());
    out.emplace_back(std::string(")"));
    return detail::ExprAccess::make(std::move(out), std::nullopt);
}

/**
 * @brief Builds an aggregate over a column, such as `SUM("o"."total")`.
 * @param function The SQL function name.
 * @param argument The column the function applies to.
 * @param distinct Whether to add the DISTINCT keyword.
 * @return The expression column; it carries the argument's error, if any.
 */
Column aggregateOf(std::string_view function, const Column& argument, bool distinct = false) {
    if (detail::ColumnAccess::error(argument)) {
        return detail::ColumnAccess::expression("", detail::ColumnAccess::error(argument));
    }
    std::string sql = std::string(function) + "(" + (distinct ? "DISTINCT " : "") +
                      detail::ColumnAccess::ref(argument) + ")";
    return detail::ColumnAccess::expression(std::move(sql), std::nullopt);
}

} // namespace

// ---------------------------------------------------------------------------
// Expr
// ---------------------------------------------------------------------------

Expr Expr::param(Value value) {
    std::vector<detail::ExprPiece> pieces;
    pieces.emplace_back(std::move(value));
    return detail::ExprAccess::make(std::move(pieces), std::nullopt);
}

Expr Expr::raw(std::string sql) {
    if (sql.empty()) {
        return fail("raw SQL fragment is empty");
    }
    std::vector<detail::ExprPiece> pieces;
    pieces.emplace_back(std::move(sql));
    return detail::ExprAccess::make(std::move(pieces), std::nullopt);
}

Expr Expr::exists(const Select& sub) {
    std::vector<detail::ExprPiece> pieces;
    pieces.emplace_back(std::string("EXISTS ("));
    pieces.emplace_back(std::make_shared<const Select>(sub));
    pieces.emplace_back(std::string(")"));
    return detail::ExprAccess::make(std::move(pieces), std::nullopt);
}

Expr operator&&(const Expr& lhs, const Expr& rhs) {
    return joinBoolean(lhs, "AND", rhs);
}

Expr operator||(const Expr& lhs, const Expr& rhs) {
    return joinBoolean(lhs, "OR", rhs);
}

Expr operator!(const Expr& expr) {
    if (detail::ExprAccess::error(expr)) {
        return detail::ExprAccess::make({}, detail::ExprAccess::error(expr));
    }
    if (detail::ExprAccess::pieces(expr).empty()) {
        return fail("empty condition used with NOT");
    }
    std::vector<detail::ExprPiece> out;
    out.emplace_back(std::string("NOT ("));
    const auto& p = detail::ExprAccess::pieces(expr);
    out.insert(out.end(), p.begin(), p.end());
    out.emplace_back(std::string(")"));
    return detail::ExprAccess::make(std::move(out), std::nullopt);
}

// ---------------------------------------------------------------------------
// Column
// ---------------------------------------------------------------------------

Column::Column(std::string name) : name_(std::move(name)) {
    if (name_.empty()) {
        error_ = std::string("column name is empty");
    }
}

Column::Column(std::string table, std::string name) : name_(std::move(name)), table_(std::move(table)) {
    if (table_->empty()) {
        table_.reset(); // an empty qualifier means an unqualified column, e.g. Column("", alias)
    }
    if (name_.empty()) {
        error_ = std::string("column name is empty");
    }
}

Column::Column(ExpressionTag, std::string sql, std::optional<std::string> error)
    : expression_(std::move(sql)), error_(std::move(error)) {}

Column Column::as(std::string alias) const {
    Column copy = *this;
    if (alias.empty() && !copy.error_) {
        copy.error_ = std::string("alias is empty");
    }
    copy.alias_ = std::move(alias);
    return copy;
}

Column Column::count() {
    return detail::ColumnAccess::expression("COUNT(*)", std::nullopt);
}

Column Column::count(const Column& column) {
    return aggregateOf("COUNT", column);
}

Column Column::countDistinct(const Column& column) {
    return aggregateOf("COUNT", column, true);
}

Column Column::sum(const Column& column) {
    return aggregateOf("SUM", column);
}

Column Column::avg(const Column& column) {
    return aggregateOf("AVG", column);
}

Column Column::min(const Column& column) {
    return aggregateOf("MIN", column);
}

Column Column::max(const Column& column) {
    return aggregateOf("MAX", column);
}

Expr Column::compare(detail::CompareOp op, Value value) const {
    if (error_) {
        return fail(*error_);
    }
    if (std::holds_alternative<std::monostate>(value)) {
        // SQL never matches "= NULL": translate to the IS NULL forms.
        if (op == detail::CompareOp::Equal) {
            return isNull();
        }
        if (op == detail::CompareOp::NotEqual) {
            return isNotNull();
        }
        return fail("ordering comparison with NULL is not allowed; use isNull() or isNotNull()");
    }
    std::vector<detail::ExprPiece> pieces;
    pieces.emplace_back(detail::ColumnAccess::ref(*this) + " " + std::string(opSql(op)) + " ");
    pieces.emplace_back(std::move(value));
    return detail::ExprAccess::make(std::move(pieces), std::nullopt);
}

Expr Column::compareColumn(detail::CompareOp op, const Column& other) const {
    if (error_) {
        return fail(*error_);
    }
    if (other.error_) {
        return fail(*other.error_);
    }
    std::string sql = detail::ColumnAccess::ref(*this) + " " + std::string(opSql(op)) + " " +
                      detail::ColumnAccess::ref(other);
    std::vector<detail::ExprPiece> pieces;
    pieces.emplace_back(std::move(sql));
    return detail::ExprAccess::make(std::move(pieces), std::nullopt);
}

Expr Column::compareSelect(detail::CompareOp op, const Select& sub) const {
    if (error_) {
        return fail(*error_);
    }
    std::vector<detail::ExprPiece> pieces;
    pieces.emplace_back(detail::ColumnAccess::ref(*this) + " " + std::string(opSql(op)) + " (");
    pieces.emplace_back(std::make_shared<const Select>(sub));
    pieces.emplace_back(std::string(")"));
    return detail::ExprAccess::make(std::move(pieces), std::nullopt);
}

Expr Column::matchValue(Value pattern) const {
    if (error_) {
        return fail(*error_);
    }
    if (std::holds_alternative<std::monostate>(pattern)) {
        return fail("LIKE with a NULL pattern never matches; use isNull()");
    }
    std::vector<detail::ExprPiece> pieces;
    pieces.emplace_back(detail::ColumnAccess::ref(*this) + " LIKE ");
    pieces.emplace_back(std::move(pattern));
    return detail::ExprAccess::make(std::move(pieces), std::nullopt);
}

Expr Column::inValues(std::vector<Value> values) const {
    if (error_) {
        return fail(*error_);
    }
    if (values.empty()) {
        return fail("IN with an empty list of values is not allowed");
    }
    std::vector<detail::ExprPiece> pieces;
    pieces.emplace_back(detail::ColumnAccess::ref(*this) + " IN (");
    for (std::size_t i = 0; i < values.size(); ++i) {
        if (i > 0) {
            pieces.emplace_back(std::string(", "));
        }
        pieces.emplace_back(std::move(values[i]));
    }
    pieces.emplace_back(std::string(")"));
    return detail::ExprAccess::make(std::move(pieces), std::nullopt);
}

Expr Column::inSelect(const Select& sub) const {
    if (error_) {
        return fail(*error_);
    }
    std::vector<detail::ExprPiece> pieces;
    pieces.emplace_back(detail::ColumnAccess::ref(*this) + " IN (");
    pieces.emplace_back(std::make_shared<const Select>(sub));
    pieces.emplace_back(std::string(")"));
    return detail::ExprAccess::make(std::move(pieces), std::nullopt);
}

Expr Column::in(const Select& sub) const {
    return inSelect(sub);
}

Expr Column::notIn(const Select& sub) const {
    return !inSelect(sub);
}

Expr Column::betweenValues(Value low, Value high) const {
    if (error_) {
        return fail(*error_);
    }
    if (std::holds_alternative<std::monostate>(low) || std::holds_alternative<std::monostate>(high)) {
        return fail("BETWEEN with a NULL bound is not allowed");
    }
    std::vector<detail::ExprPiece> pieces;
    pieces.emplace_back(detail::ColumnAccess::ref(*this) + " BETWEEN ");
    pieces.emplace_back(std::move(low));
    pieces.emplace_back(std::string(" AND "));
    pieces.emplace_back(std::move(high));
    return detail::ExprAccess::make(std::move(pieces), std::nullopt);
}

Expr Column::isNull() const {
    if (error_) {
        return fail(*error_);
    }
    std::vector<detail::ExprPiece> pieces;
    pieces.emplace_back(detail::ColumnAccess::ref(*this) + " IS NULL");
    return detail::ExprAccess::make(std::move(pieces), std::nullopt);
}

Expr Column::isNotNull() const {
    if (error_) {
        return fail(*error_);
    }
    std::vector<detail::ExprPiece> pieces;
    pieces.emplace_back(detail::ColumnAccess::ref(*this) + " IS NOT NULL");
    return detail::ExprAccess::make(std::move(pieces), std::nullopt);
}

Expr Column::operator==(const Column& other) const { return compareColumn(detail::CompareOp::Equal, other); }
Expr Column::operator!=(const Column& other) const { return compareColumn(detail::CompareOp::NotEqual, other); }
Expr Column::operator<(const Column& other) const { return compareColumn(detail::CompareOp::Less, other); }
Expr Column::operator<=(const Column& other) const { return compareColumn(detail::CompareOp::LessEqual, other); }
Expr Column::operator>(const Column& other) const { return compareColumn(detail::CompareOp::Greater, other); }
Expr Column::operator>=(const Column& other) const { return compareColumn(detail::CompareOp::GreaterEqual, other); }

Expr Column::operator==(const Select& sub) const { return compareSelect(detail::CompareOp::Equal, sub); }
Expr Column::operator!=(const Select& sub) const { return compareSelect(detail::CompareOp::NotEqual, sub); }
Expr Column::operator<(const Select& sub) const { return compareSelect(detail::CompareOp::Less, sub); }
Expr Column::operator<=(const Select& sub) const { return compareSelect(detail::CompareOp::LessEqual, sub); }
Expr Column::operator>(const Select& sub) const { return compareSelect(detail::CompareOp::Greater, sub); }
Expr Column::operator>=(const Select& sub) const { return compareSelect(detail::CompareOp::GreaterEqual, sub); }

} // namespace TK4CPP::DB
