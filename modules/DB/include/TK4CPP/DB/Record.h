/**
 * @file Record.h
 * @brief Named row of values: the same type describes a row to insert and a row read back.
 * @details A Record maps column names to Values. The rows of one query share the same column-name list,
 *          so a result set of many rows keeps the names only once. Values are read back with get<T>(),
 *          which checks the type and reports a problem as an Error instead of silently converting it.
 *
 * @par Example
 * @code
 * TK4CPP::DB::Record r;
 * r.set("id", std::int64_t{7}).set("name", "Ann").set("score", std::optional<double>{});
 * auto ins = table.insert().values(r);                       // one column per entry
 * auto rows = TK4CPP::DB::toRecords(*rs);                    // rows of a ResultSet
 * auto name = rows[0].get<std::string>("name");              // Result<std::string>
 * auto score = rows[0].get<std::optional<double>>("score");  // NULL is std::nullopt
 * @endcode
 */
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "TK4CPP/DB/Error.h"
#include "TK4CPP/DB/Expr.h"
#include "TK4CPP/DB/Export.h"
#include "TK4CPP/DB/Value.h"

namespace TK4CPP::DB {

class Record;

namespace detail {

template <class T>
struct is_optional : std::false_type {};

template <class U>
struct is_optional<std::optional<U>> : std::true_type {
    using inner = U;
};

/** @brief Integer types get_as<> accepts (bool is stored as an integer but read as one too). */
template <class T>
concept ReadableInteger = std::integral<T> && !std::same_as<T, bool>;

/**
 * @brief Reads a Value as type T, failing for NULL (unless T is optional) or for another type.
 * @details Integers are range-checked. An integer is accepted where a double is asked for, but a double is
 *          never truncated to an integer.
 */
template <class T>
Result<T> extract(const Value& v, std::string_view column) {
    const auto mismatch = [&](std::string_view what) {
        return Error{ErrorCode::InvalidArgument,
                     "column '" + std::string(column) + "': " + std::string(what)};
    };
    if constexpr (is_optional<T>::value) {
        if (std::holds_alternative<std::monostate>(v)) {
            return T{};
        }
        auto inner = extract<typename is_optional<T>::inner>(v, column);
        if (!inner) {
            return std::unexpected(inner.error());
        }
        return T{std::move(*inner)};
    } else if constexpr (ReadableInteger<T>) {
        if (const auto* p = std::get_if<std::int64_t>(&v)) {
            if (!std::in_range<T>(*p)) {
                return std::unexpected(mismatch("integer out of range"));
            }
            return static_cast<T>(*p);
        }
        return std::unexpected(mismatch("NULL or not an integer"));
    } else if constexpr (std::same_as<T, bool>) {
        if (const auto* p = std::get_if<std::int64_t>(&v); p && (*p == 0 || *p == 1)) {
            return *p == 1;
        }
        return std::unexpected(mismatch("NULL or not a 0/1 integer"));
    } else if constexpr (std::floating_point<T>) {
        if (const auto* d = std::get_if<double>(&v)) {
            return static_cast<T>(*d);
        }
        if (const auto* i = std::get_if<std::int64_t>(&v)) {
            return static_cast<T>(*i);
        }
        return std::unexpected(mismatch("NULL or not a number"));
    } else if constexpr (std::same_as<T, std::string>) {
        if (const auto* s = std::get_if<std::string>(&v)) {
            return *s;
        }
        return std::unexpected(mismatch("NULL or not text"));
    } else if constexpr (std::same_as<T, Blob>) {
        if (const auto* b = std::get_if<Blob>(&v)) {
            return *b;
        }
        return std::unexpected(mismatch("NULL or not a BLOB"));
    } else {
        static_assert(sizeof(T) == 0, "TK4CPP::DB::Record::get: unsupported type");
    }
}

} // namespace detail

/**
 * @class Record
 * @brief Named values of one row.
 * @details Setting a column that already exists replaces its value. Copies are cheap for the column names,
 *          which are shared until one copy changes its column list (copy on write).
 */
class TK4CPP_DB_EXPORT Record {
public:
    /** @brief An empty record with no columns. */
    Record() = default;

    /**
     * @brief Sets the value of a column, adding the column if it does not exist yet.
     * @tparam T An integer (bool included), double, string, string_view, const char*, Blob, Value, or an
     *           optional of one of them. An empty optional is stored as NULL.
     * @param column The column name.
     * @param value  The value; converted as described above.
     * @return This record, so calls can be chained.
     */
    template <class T>
    Record& set(std::string column, const T& value) {
        Value converted = detail::toValue(value);
        if (const auto pos = indexOf(column)) {
            values_[*pos] = std::move(converted);
            return *this;
        }
        ensureOwnColumns();
        names_->push_back(std::move(column));
        values_.push_back(std::move(converted));
        return *this;
    }

    /** @brief Number of columns. */
    [[nodiscard]] std::size_t size() const noexcept { return values_.size(); }

    /** @brief Column names, in the order they were set (or in SELECT order for a row of a result). */
    [[nodiscard]] const std::vector<std::string>& columns() const noexcept;

    /**
     * @brief Tells whether the record has a column with that name.
     * @param column The column name.
     * @return `true` when the column exists.
     */
    [[nodiscard]] bool has(std::string_view column) const noexcept { return indexOf(column).has_value(); }

    /**
     * @brief Value at a position.
     * @param index Zero-based position; must be less than size().
     * @return The value (std::monostate for NULL).
     */
    [[nodiscard]] const Value& value(std::size_t index) const noexcept { return values_[index]; }

    /**
     * @brief Reads a column as type T.
     * @tparam T The type to read: an integer, bool, double, std::string, Blob, or std::optional of one of
     *           them. Asking for a non-optional type of a NULL value is an error.
     * @param column The column name.
     * @return The value, or an Error (InvalidArgument) for a missing column, a NULL in a non-optional
     *         type, a type mismatch, or an integer out of range.
     */
    template <class T>
    [[nodiscard]] Result<T> get(std::string_view column) const {
        const auto pos = indexOf(column);
        if (!pos) {
            return std::unexpected(Error{ErrorCode::InvalidArgument, "no column '" + std::string(column) + "'"});
        }
        return detail::extract<T>(values_[*pos], column);
    }

    /**
     * @brief The values as named statement parameters, ready for execute() or query().
     * @return A Params map with one entry per column.
     */
    [[nodiscard]] Params toParams() const;

private:
    friend std::vector<Record> toRecords(const ResultSet& rs);

    /** @brief Builds a row from a shared column list and its values (used for result sets). */
    Record(std::shared_ptr<std::vector<std::string>> names, std::vector<Value> values) noexcept
        : names_(std::move(names)), values_(std::move(values)) {}

    /** @brief Position of a column, if present. */
    [[nodiscard]] std::optional<std::size_t> indexOf(std::string_view column) const noexcept;

    /** @brief Makes the column list private to this record before it changes (copy on write). */
    void ensureOwnColumns();

    std::shared_ptr<std::vector<std::string>> names_;  ///< Column names; may be shared between records.
    std::vector<Value> values_;                        ///< One value per column, same order.
};

/**
 * @brief Splits a result set into records, one per row.
 * @details All the records share one column-name list.
 * @param rs The result set.
 * @return The records, in the order of the rows.
 */
[[nodiscard]] TK4CPP_DB_EXPORT std::vector<Record> toRecords(const ResultSet& rs);

} // namespace TK4CPP::DB
