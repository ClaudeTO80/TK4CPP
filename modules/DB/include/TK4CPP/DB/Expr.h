/**
 * @file Expr.h
 * @brief Columns, aggregates, subqueries and boolean SQL conditions of the TK4CPP::DB query builder.
 * @details Conditions are written with C++ operators, for example `age >= 18 && !(name == "Bob")`.
 *          Every literal value becomes a named parameter when the query is built, so user data never
 *          becomes SQL text. Comparing a column with a NULL `Value` produces `IS NULL` / `IS NOT NULL`.
 *          A subquery is a Select passed as an operand; it is rendered in place, with its own parameters.
 */
#pragma once

#include <concepts>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "TK4CPP/DB/Export.h"
#include "TK4CPP/DB/Value.h"

namespace TK4CPP::DB {

class Expr;
class Column;
class Select;

/**
 * @brief A type that can be used as a literal in a condition: a Value, an integer, a floating-point
 *        number or a string.
 */
template <class T>
concept ValueLike = std::same_as<std::remove_cvref_t<T>, Value> || std::integral<T> ||
                    std::floating_point<T> || std::convertible_to<T, std::string_view>;

namespace detail {

/**
 * @brief One fragment of a condition: SQL text, a value (which becomes a parameter), or a subquery
 *        (which is rendered in place, without parentheses).
 */
using ExprPiece = std::variant<std::string, Value, std::shared_ptr<const Select>>;

/** @brief Comparison operators of Column. */
enum class CompareOp { Equal, NotEqual, Less, LessEqual, Greater, GreaterEqual };

/** @brief Literal of type Value: returned as is. */
inline Value toValue(Value v) { return v; }

/** @brief Integer literal to Value (int64). */
template <std::integral T>
Value toValue(T v) {
    return static_cast<std::int64_t>(v);
}

/** @brief Floating-point literal to Value (double). */
template <std::floating_point T>
Value toValue(T v) {
    return static_cast<double>(v);
}

/** @brief String-like literal (std::string, std::string_view, const char*) to Value (text). */
template <class T>
    requires(std::convertible_to<T, std::string_view> && !std::integral<T> && !std::floating_point<T> &&
             !std::same_as<T, Value>)
Value toValue(T v) {
    return std::string(std::string_view(v));
}

/** @brief Binary literal to Value (BLOB). */
inline Value toValue(const Blob& v) { return v; }

/** @brief Optional literal to Value: an empty optional is NULL. */
template <class T>
Value toValue(const std::optional<T>& o) {
    return o ? toValue(*o) : Value{std::monostate{}};
}

/**
 * @brief Quotes an SQL identifier with double quotes, doubling any embedded quote.
 * @param identifier The raw identifier, such as a table or column name.
 * @return The quoted identifier, for example `"users"`.
 */
inline std::string quoteIdentifier(std::string_view identifier) {
    std::string out;
    out.reserve(identifier.size() + 2);
    out += '"';
    for (char c : identifier) {
        if (c == '"') {
            out += '"';
        }
        out += c;
    }
    out += '"';
    return out;
}

/** @brief Internal access to the private state of Expr (implemented in ExprAccess.h). */
struct ExprAccess;

/** @brief Internal access to the private state of Column (implemented in ExprAccess.h). */
struct ColumnAccess;

} // namespace detail

/**
 * @class Expr
 * @brief A boolean SQL condition, or a fragment of one, that can be combined with `&&`, `||` and `!`.
 * @details Obtain conditions from Column (`col == 1`, `col.isNull()`, ...), then combine them.
 *          Combined conditions are always parenthesised, so the precedence written in C++ is the
 *          precedence of the SQL.
 *
 * @par Example
 * @code
 * auto adults = (age >= 18) && !(name == "Bob");
 * @endcode
 */
class TK4CPP_DB_EXPORT Expr {
public:
    /**
     * @brief Creates an empty condition. Using it in a query is an error (InvalidArgument).
     */
    Expr() = default;

    /**
     * @brief A bound parameter: it renders as a placeholder and the value travels separately.
     * @param value The value to bind.
     * @return The expression holding the parameter.
     */
    [[nodiscard]] static Expr param(Value value);

    /**
     * @brief Literal SQL text, copied as it is.
     * @param sql The SQL fragment. Never put user data in it: use param() or a Column comparison.
     * @return The expression holding the text.
     */
    [[nodiscard]] static Expr raw(std::string sql);

    /**
     * @brief `EXISTS (subquery)`.
     * @param sub The subquery; it may refer to columns of the outer query (correlated subquery).
     * @return The condition.
     */
    [[nodiscard]] static Expr exists(const Select& sub);

private:
    std::vector<detail::ExprPiece> pieces_;
    std::optional<std::string> error_;

    friend struct detail::ExprAccess;
};

/**
 * @brief Logical AND of two conditions, rendered as `(lhs AND rhs)`.
 * @param lhs Left condition.
 * @param rhs Right condition.
 * @return The combined condition.
 */
TK4CPP_DB_EXPORT Expr operator&&(const Expr& lhs, const Expr& rhs);

/**
 * @brief Logical OR of two conditions, rendered as `(lhs OR rhs)`.
 * @param lhs Left condition.
 * @param rhs Right condition.
 * @return The combined condition.
 */
TK4CPP_DB_EXPORT Expr operator||(const Expr& lhs, const Expr& rhs);

/**
 * @brief Logical negation of a condition, rendered as `NOT (expr)`.
 * @param expr The condition to negate.
 * @return The negated condition.
 */
TK4CPP_DB_EXPORT Expr operator!(const Expr& expr);

/**
 * @class Column
 * @brief A reference to a column, an aggregate, or any value that can be compared in a condition.
 * @details A Column is qualified with its table (or the alias of the table). Comparisons with a literal
 *          bind the literal as a parameter; comparisons with another Column compare the two; comparisons
 *          with a Select compare against a subquery. Write the column on the left: `col == 1`, not `1 == col`.
 *
 *          `as()` gives a SELECT-list alias (`SELECT ... AS "alias"`); it does not change the column when it
 *          is compared. To sort or group by an alias, use `Column("", alias)`, which renders as `"alias"`.
 *
 * @par Example
 * @code
 * Table orders = Table{"orders"}.as("o");
 * auto spent = Column::sum(orders.column("total")).as("spent");   // SUM("o"."total") AS "spent"
 * @endcode
 */
class TK4CPP_DB_EXPORT Column {
public:
    /**
     * @brief An unqualified column.
     * @param name The column name. An empty name is reported as an error when the column is used.
     */
    explicit Column(std::string name);

    /**
     * @brief A column qualified with its table, or with the alias of the table.
     * @param table The table name or alias; an empty string gives an unqualified column.
     * @param name  The column name.
     */
    Column(std::string table, std::string name);

    /** @brief The column name. */
    [[nodiscard]] const std::string& name() const noexcept { return name_; }

    /** @brief The table name or alias, if the column is qualified. */
    [[nodiscard]] const std::optional<std::string>& table() const noexcept { return table_; }

    /** @brief The SELECT-list alias, if one was set with as(). */
    [[nodiscard]] const std::optional<std::string>& alias() const noexcept { return alias_; }

    /**
     * @brief Sets the SELECT-list alias of this column.
     * @param alias The alias; must not be empty.
     * @return A copy of the column with the alias.
     */
    [[nodiscard]] Column as(std::string alias) const;

    /** @brief `COUNT(*)`. */
    [[nodiscard]] static Column count();

    /** @brief `COUNT(column)`. */
    [[nodiscard]] static Column count(const Column& column);

    /** @brief `COUNT(DISTINCT column)`. */
    [[nodiscard]] static Column countDistinct(const Column& column);

    /** @brief `SUM(column)`. */
    [[nodiscard]] static Column sum(const Column& column);

    /** @brief `AVG(column)`. */
    [[nodiscard]] static Column avg(const Column& column);

    /** @brief `MIN(column)`. */
    [[nodiscard]] static Column min(const Column& column);

    /** @brief `MAX(column)`. */
    [[nodiscard]] static Column max(const Column& column);

    /** @brief `column = value`; a NULL value renders as `IS NULL`. */
    template <ValueLike T>
    [[nodiscard]] Expr operator==(T value) const {
        return compare(detail::CompareOp::Equal, detail::toValue(std::move(value)));
    }
    /** @brief `column <> value`; a NULL value renders as `IS NOT NULL`. */
    template <ValueLike T>
    [[nodiscard]] Expr operator!=(T value) const {
        return compare(detail::CompareOp::NotEqual, detail::toValue(std::move(value)));
    }
    /** @brief `column < value`. Comparing with NULL is an error: use isNull(). */
    template <ValueLike T>
    [[nodiscard]] Expr operator<(T value) const {
        return compare(detail::CompareOp::Less, detail::toValue(std::move(value)));
    }
    /** @brief `column <= value`. Comparing with NULL is an error. */
    template <ValueLike T>
    [[nodiscard]] Expr operator<=(T value) const {
        return compare(detail::CompareOp::LessEqual, detail::toValue(std::move(value)));
    }
    /** @brief `column > value`. Comparing with NULL is an error. */
    template <ValueLike T>
    [[nodiscard]] Expr operator>(T value) const {
        return compare(detail::CompareOp::Greater, detail::toValue(std::move(value)));
    }
    /** @brief `column >= value`. Comparing with NULL is an error. */
    template <ValueLike T>
    [[nodiscard]] Expr operator>=(T value) const {
        return compare(detail::CompareOp::GreaterEqual, detail::toValue(std::move(value)));
    }

    /** @brief `column = other`, comparing two columns. */
    [[nodiscard]] Expr operator==(const Column& other) const;
    /** @brief `column <> other`, comparing two columns. */
    [[nodiscard]] Expr operator!=(const Column& other) const;
    /** @brief `column < other`, comparing two columns. */
    [[nodiscard]] Expr operator<(const Column& other) const;
    /** @brief `column <= other`, comparing two columns. */
    [[nodiscard]] Expr operator<=(const Column& other) const;
    /** @brief `column > other`, comparing two columns. */
    [[nodiscard]] Expr operator>(const Column& other) const;
    /** @brief `column >= other`, comparing two columns. */
    [[nodiscard]] Expr operator>=(const Column& other) const;

    /** @brief `column = (subquery)`; the subquery must return one value. */
    [[nodiscard]] Expr operator==(const Select& sub) const;
    /** @brief `column <> (subquery)`. */
    [[nodiscard]] Expr operator!=(const Select& sub) const;
    /** @brief `column < (subquery)`. */
    [[nodiscard]] Expr operator<(const Select& sub) const;
    /** @brief `column <= (subquery)`. */
    [[nodiscard]] Expr operator<=(const Select& sub) const;
    /** @brief `column > (subquery)`. */
    [[nodiscard]] Expr operator>(const Select& sub) const;
    /** @brief `column >= (subquery)`. */
    [[nodiscard]] Expr operator>=(const Select& sub) const;

    /** @brief `column IS NULL`. */
    [[nodiscard]] Expr isNull() const;
    /** @brief `column IS NOT NULL`. */
    [[nodiscard]] Expr isNotNull() const;

    /** @brief `column LIKE pattern`. */
    template <ValueLike T>
    [[nodiscard]] Expr like(T pattern) const {
        return matchValue(detail::toValue(std::move(pattern)));
    }

    /**
     * @brief `column IN (v1, v2, ...)`. An empty list is an error.
     * @param values The values to test against.
     */
    template <ValueLike T>
    [[nodiscard]] Expr in(std::initializer_list<T> values) const {
        std::vector<Value> converted;
        converted.reserve(values.size());
        for (const auto& v : values) {
            converted.push_back(detail::toValue(v));
        }
        return inValues(std::move(converted));
    }

    /**
     * @brief `NOT (column IN (v1, v2, ...))`. An empty list is an error.
     * @param values The values to exclude.
     */
    template <ValueLike T>
    [[nodiscard]] Expr notIn(std::initializer_list<T> values) const {
        return !in(values);
    }

    /**
     * @brief `column IN (subquery)`; the subquery must return one column.
     * @param sub The subquery.
     */
    [[nodiscard]] Expr in(const Select& sub) const;

    /**
     * @brief `NOT (column IN (subquery))`.
     * @param sub The subquery.
     */
    [[nodiscard]] Expr notIn(const Select& sub) const;

    /** @brief `column BETWEEN low AND high`. */
    template <ValueLike T>
    [[nodiscard]] Expr between(T low, T high) const {
        return betweenValues(detail::toValue(std::move(low)), detail::toValue(std::move(high)));
    }

private:
    /** @brief Tag selecting the constructor that makes an expression column. */
    struct ExpressionTag {};

    /** @brief Expression column, such as an aggregate; see detail::ColumnAccess. */
    Column(ExpressionTag, std::string sql, std::optional<std::string> error);

    std::string name_;
    std::optional<std::string> table_;
    std::optional<std::string> expression_;
    std::optional<std::string> alias_;
    std::optional<std::string> error_;

    friend struct detail::ColumnAccess;

    [[nodiscard]] Expr compare(detail::CompareOp op, Value value) const;
    [[nodiscard]] Expr compareColumn(detail::CompareOp op, const Column& other) const;
    [[nodiscard]] Expr compareSelect(detail::CompareOp op, const Select& sub) const;
    [[nodiscard]] Expr matchValue(Value pattern) const;
    [[nodiscard]] Expr inValues(std::vector<Value> values) const;
    [[nodiscard]] Expr inSelect(const Select& sub) const;
    [[nodiscard]] Expr betweenValues(Value low, Value high) const;
};

} // namespace TK4CPP::DB
