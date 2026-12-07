/**
 * @file Expr.h
 * @brief Column references and boolean SQL conditions of the TK4CPP::DB query builder.
 * @details Conditions are written with C++ operators, for example `age >= 18 && !(name == "Bob")`.
 *          Every literal value becomes a named parameter when the query is built, so user data never
 *          becomes SQL text. Comparing a column with a NULL `Value` produces `IS NULL` / `IS NOT NULL`.
 */
#pragma once

#include <concepts>
#include <cstdint>
#include <initializer_list>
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

/**
 * @brief A type that can be used as a literal in a condition: a Value, an integer, a floating-point
 *        number or a string.
 */
template <class T>
concept ValueLike = std::same_as<std::remove_cvref_t<T>, Value> || std::integral<T> ||
                    std::floating_point<T> || std::convertible_to<T, std::string_view>;

namespace detail {

/** @brief One fragment of a condition: SQL text, or a value that becomes a parameter. */
using ExprPiece = std::variant<std::string, Value>;

/** @brief Comparison operators of Column. */
enum class CompareOp { Equal, NotEqual, Less, LessEqual, Greater, GreaterEqual };

/**
 * @brief Converts a literal to a Value.
 * @details Integers become int64, floating-point numbers become double, and strings become text.
 */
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

/** @brief Internal access to the private state of Expr (implemented in Expr.cpp). */
struct ExprAccess;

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
 * @brief A reference to a column, optionally qualified with its table.
 * @details Comparisons with a literal bind the literal as a parameter; comparisons with another Column
 *          compare the two columns. Write the column on the left: `col == 1`, not `1 == col`.
 */
class TK4CPP_DB_EXPORT Column {
public:
    /**
     * @brief An unqualified column.
     * @param name The column name.
     */
    explicit Column(std::string name);

    /**
     * @brief A column qualified with its table.
     * @param table The table name.
     * @param name The column name.
     */
    Column(std::string table, std::string name);

    /** @brief The column name. */
    [[nodiscard]] const std::string& name() const noexcept { return name_; }

    /** @brief The table name, if the column is qualified. */
    [[nodiscard]] const std::optional<std::string>& table() const noexcept { return table_; }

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

    /** @brief `column BETWEEN low AND high`. */
    template <ValueLike T>
    [[nodiscard]] Expr between(T low, T high) const {
        return betweenValues(detail::toValue(std::move(low)), detail::toValue(std::move(high)));
    }

private:
    std::string name_;
    std::optional<std::string> table_;

    [[nodiscard]] Expr compare(detail::CompareOp op, Value value) const;
    [[nodiscard]] Expr compareColumn(detail::CompareOp op, const Column& other) const;
    [[nodiscard]] Expr matchValue(Value pattern) const;
    [[nodiscard]] Expr inValues(std::vector<Value> values) const;
    [[nodiscard]] Expr betweenValues(Value low, Value high) const;
};

} // namespace TK4CPP::DB
