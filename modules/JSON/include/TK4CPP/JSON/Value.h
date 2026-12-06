/**
 * @file Value.h
 * @brief Backend-independent JSON value type.
 *
 * `TK4CPP::JSON::Value` is a tree of JSON values that does not depend on the parser backend.
 * The backend selected at build time (see `TK4CPP_JSON_BACKEND`) only converts text to and from
 * this tree, so code written against this header behaves the same way with either backend,
 * apart from the differences listed below.
 *
 * @par Numbers
 *  - A number parsed without fraction or exponent, or one whose value is integral and within
 *    the exact range of `double` (|x| <= 2^53), is held as an **Integer** (`std::int64_t`).
 *  - Every other number is held as a **Real** (`double`).
 *  - `asInt64()` accepts an Integer, and a Real whose value is integral and fits in `int64_t`.
 *  - `asDouble()` accepts both kinds.
 *  - The jsoncpp and nlohmann/json backends keep integers beyond 2^53 exact; the picojson backend
 *    stores every number as `double`, so such integers lose precision there. Unsigned values above
 *    `INT64_MAX` are held as Real by all backends.
 *  - Non-finite reals (NaN, infinity) are serialized as `null`.
 *
 * @par Strings
 *  - Strings are expected to be valid UTF-8. The jsoncpp and picojson backends write invalid bytes
 *    through unchanged; the nlohmann/json backend replaces them with U+FFFD on output.
 *
 * @par Objects
 *  - Object keys are stored in a `std::map`, so iteration and serialization are sorted by key
 *    and the original key order is not preserved.
 *  - When the same key appears twice in the input text, the last occurrence wins on both
 *    backends.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "TK4CPP/JSON/Error.h"
#include "TK4CPP/JSON/Export.h"

namespace TK4CPP::JSON {

/**
 * @class Value
 * @brief A JSON value: null, boolean, integer, real, string, array or object.
 *
 * A default-constructed Value is null. Values are copyable and movable; copies are deep.
 *
 * @par Example
 * @code
 * TK4CPP::JSON::Value root{TK4CPP::JSON::Value::Object{}};
 * if (auto r = root.set("answer", TK4CPP::JSON::Value{std::int64_t{42}}); !r) { ... }
 * auto answer = root.get("answer").and_then(
 *     [](auto ref) { return ref.get().asInt64(); });   // Result<std::int64_t>
 * @endcode
 */
class TK4CPP_JSON_EXPORT Value {
public:
    /** @brief Ordered sequence of values. */
    using Array = std::vector<Value>;
    /** @brief Key/value mapping; keys are kept sorted. */
    using Object = std::map<std::string, Value, std::less<>>;

    /** @brief The kind of value a Value currently holds. */
    enum class Type {
        Null,    ///< JSON null.
        Bool,    ///< JSON boolean.
        Integer, ///< Integral number, stored as `std::int64_t`.
        Real,    ///< Other number, stored as `double`.
        String,  ///< JSON string (UTF-8).
        Array,   ///< JSON array.
        Object   ///< JSON object.
    };

    /** @brief Constructs a null value. */
    Value() noexcept;
    /** @brief Constructs a boolean value. @param value The boolean. */
    Value(bool value) noexcept;
    /** @brief Constructs an integer value. @param value The integer. */
    Value(std::int64_t value) noexcept;
    /** @brief Constructs an integer value. @param value The integer. */
    Value(int value) noexcept;
    /** @brief Constructs a real value. @param value The number; may be non-finite. */
    Value(double value) noexcept;
    /** @brief Constructs a string value. @param value The UTF-8 text. */
    Value(std::string value);
    /** @brief Constructs a string value. @param value The UTF-8 text. */
    Value(const char* value);
    /** @brief Constructs an array. @param value The elements. */
    Value(Array value);
    /** @brief Constructs an object. @param value The members. */
    Value(Object value);

    /** @brief Returns the kind of value held. @return The Type; never throws. */
    [[nodiscard]] Type type() const noexcept;

    /** @brief @return `true` if the value is null. */
    [[nodiscard]] bool isNull() const noexcept;
    /** @brief @return `true` if the value is a boolean. */
    [[nodiscard]] bool isBool() const noexcept;
    /** @brief @return `true` if the value is an integer. */
    [[nodiscard]] bool isInteger() const noexcept;
    /** @brief @return `true` if the value is a real number (not an integer). */
    [[nodiscard]] bool isReal() const noexcept;
    /** @brief @return `true` if the value is an integer or a real number. */
    [[nodiscard]] bool isNumber() const noexcept;
    /** @brief @return `true` if the value is a string. */
    [[nodiscard]] bool isString() const noexcept;
    /** @brief @return `true` if the value is an array. */
    [[nodiscard]] bool isArray() const noexcept;
    /** @brief @return `true` if the value is an object. */
    [[nodiscard]] bool isObject() const noexcept;

    /**
     * @brief Returns the boolean held by the value.
     * @return The boolean, or TypeMismatch if the value is not a boolean.
     */
    [[nodiscard]] Result<bool> asBool() const;

    /**
     * @brief Returns the value as a 64-bit signed integer.
     * @return The integer; TypeMismatch if the value is not a number, OutOfRange if it is a real
     *         that is not integral or does not fit in `int64_t`.
     */
    [[nodiscard]] Result<std::int64_t> asInt64() const;

    /**
     * @brief Returns the value as a double.
     * @return The number (an integer is converted); TypeMismatch if the value is not a number.
     */
    [[nodiscard]] Result<double> asDouble() const;

    /**
     * @brief Returns a copy of the string held by the value.
     * @return The text; TypeMismatch if the value is not a string.
     */
    [[nodiscard]] Result<std::string> asString() const;

    /**
     * @brief Returns a reference to the array held by the value.
     * @return A reference valid while this Value is alive and unmodified; TypeMismatch otherwise.
     */
    [[nodiscard]] Result<std::reference_wrapper<const Array>> asArray() const;

    /**
     * @brief Returns a reference to the object held by the value.
     * @return A reference valid while this Value is alive and unmodified; TypeMismatch otherwise.
     */
    [[nodiscard]] Result<std::reference_wrapper<const Object>> asObject() const;

    /**
     * @brief Number of elements of an array or members of an object.
     * @return The count, or 0 for every other kind of value.
     */
    [[nodiscard]] std::size_t size() const noexcept;

    /**
     * @brief Returns the array element at @p index.
     * @param index Zero-based position.
     * @return A reference to the element; TypeMismatch if the value is not an array,
     *         IndexOutOfRange if @p index is not smaller than size().
     */
    [[nodiscard]] Result<std::reference_wrapper<const Value>> at(std::size_t index) const;

    /**
     * @brief Returns the object member called @p key.
     * @param key The member name.
     * @return A reference to the member; TypeMismatch if the value is not an object,
     *         KeyNotFound if there is no such member.
     */
    [[nodiscard]] Result<std::reference_wrapper<const Value>> get(std::string_view key) const;

    /**
     * @brief Tells whether an object has a member called @p key.
     * @param key The member name.
     * @return `true` only if the value is an object that has the member.
     */
    [[nodiscard]] bool contains(std::string_view key) const noexcept;

    /**
     * @brief Sets (or replaces) a member of an object.
     * @param key The member name.
     * @param value The new member value.
     * @return Nothing on success; TypeMismatch if the value is not an object.
     */
    [[nodiscard]] Result<void> set(std::string key, Value value);

    /**
     * @brief Appends an element to an array.
     * @param value The element to append.
     * @return Nothing on success; TypeMismatch if the value is not an array.
     */
    [[nodiscard]] Result<void> push(Value value);

    /**
     * @brief Structural equality.
     * @details An Integer and a Real are different even when they hold the same number.
     * @param other The value to compare with.
     * @return `true` if both values have the same kind and contents.
     */
    [[nodiscard]] bool operator==(const Value& other) const;

private:
    std::variant<std::nullptr_t, bool, std::int64_t, double, std::string, Array, Object> data_;
};

} // namespace TK4CPP::JSON
