/**
 * @file Value.cpp
 * @brief Implementation of the backend-independent TK4CPP::JSON::Value.
 */
#include "TK4CPP/JSON/Value.h"

#include <cmath>
#include <utility>

namespace TK4CPP::JSON {

std::string_view toString(ErrorCode code) noexcept {
    switch (code) {
        case ErrorCode::ParseError:       return "ParseError";
        case ErrorCode::TypeMismatch:     return "TypeMismatch";
        case ErrorCode::KeyNotFound:      return "KeyNotFound";
        case ErrorCode::IndexOutOfRange:  return "IndexOutOfRange";
        case ErrorCode::OutOfRange:       return "OutOfRange";
    }
    return "Unknown";
}

Value::Value() noexcept : data_(std::in_place_type<std::nullptr_t>, nullptr) {}
Value::Value(bool value) noexcept : data_(std::in_place_type<bool>, value) {}
Value::Value(std::int64_t value) noexcept : data_(std::in_place_type<std::int64_t>, value) {}
Value::Value(int value) noexcept : data_(std::in_place_type<std::int64_t>, static_cast<std::int64_t>(value)) {}
Value::Value(double value) noexcept : data_(std::in_place_type<double>, value) {}
Value::Value(std::string value) : data_(std::in_place_type<std::string>, std::move(value)) {}
Value::Value(const char* value) : data_(std::in_place_type<std::string>, value) {}
Value::Value(Array value) : data_(std::in_place_type<Array>, std::move(value)) {}
Value::Value(Object value) : data_(std::in_place_type<Object>, std::move(value)) {}

Value::Type Value::type() const noexcept {
    switch (data_.index()) {
        case 0: return Type::Null;
        case 1: return Type::Bool;
        case 2: return Type::Integer;
        case 3: return Type::Real;
        case 4: return Type::String;
        case 5: return Type::Array;
        case 6: return Type::Object;
        default: return Type::Null; // unreachable: the variant always holds one alternative
    }
}

bool Value::isNull() const noexcept { return type() == Type::Null; }
bool Value::isBool() const noexcept { return type() == Type::Bool; }
bool Value::isInteger() const noexcept { return type() == Type::Integer; }
bool Value::isReal() const noexcept { return type() == Type::Real; }
bool Value::isNumber() const noexcept { return isInteger() || isReal(); }
bool Value::isString() const noexcept { return type() == Type::String; }
bool Value::isArray() const noexcept { return type() == Type::Array; }
bool Value::isObject() const noexcept { return type() == Type::Object; }

Result<bool> Value::asBool() const {
    if (const auto* b = std::get_if<bool>(&data_)) {
        return *b;
    }
    return std::unexpected(Error{ErrorCode::TypeMismatch, "value is not a boolean"});
}

Result<std::int64_t> Value::asInt64() const {
    if (const auto* i = std::get_if<std::int64_t>(&data_)) {
        return *i;
    }
    if (const auto* d = std::get_if<double>(&data_)) {
        // Valid range is [-2^63, 2^63): both bounds are exactly representable as double.
        constexpr double kLow = -9223372036854775808.0;
        constexpr double kHighExclusive = 9223372036854775808.0;
        if (std::isfinite(*d) && std::trunc(*d) == *d && *d >= kLow && *d < kHighExclusive) {
            return static_cast<std::int64_t>(*d);
        }
        return std::unexpected(Error{ErrorCode::OutOfRange,
                                     "real value is not an integer representable as int64"});
    }
    return std::unexpected(Error{ErrorCode::TypeMismatch, "value is not a number"});
}

Result<double> Value::asDouble() const {
    if (const auto* d = std::get_if<double>(&data_)) {
        return *d;
    }
    if (const auto* i = std::get_if<std::int64_t>(&data_)) {
        return static_cast<double>(*i);
    }
    return std::unexpected(Error{ErrorCode::TypeMismatch, "value is not a number"});
}

Result<std::string> Value::asString() const {
    if (const auto* s = std::get_if<std::string>(&data_)) {
        return *s;
    }
    return std::unexpected(Error{ErrorCode::TypeMismatch, "value is not a string"});
}

Result<std::reference_wrapper<const Value::Array>> Value::asArray() const {
    if (const auto* a = std::get_if<Array>(&data_)) {
        return std::cref(*a);
    }
    return std::unexpected(Error{ErrorCode::TypeMismatch, "value is not an array"});
}

Result<std::reference_wrapper<const Value::Object>> Value::asObject() const {
    if (const auto* o = std::get_if<Object>(&data_)) {
        return std::cref(*o);
    }
    return std::unexpected(Error{ErrorCode::TypeMismatch, "value is not an object"});
}

std::size_t Value::size() const noexcept {
    if (const auto* a = std::get_if<Array>(&data_)) {
        return a->size();
    }
    if (const auto* o = std::get_if<Object>(&data_)) {
        return o->size();
    }
    return 0;
}

Result<std::reference_wrapper<const Value>> Value::at(std::size_t index) const {
    const auto* a = std::get_if<Array>(&data_);
    if (a == nullptr) {
        return std::unexpected(Error{ErrorCode::TypeMismatch, "value is not an array"});
    }
    if (index >= a->size()) {
        return std::unexpected(Error{ErrorCode::IndexOutOfRange,
                                     "array index " + std::to_string(index) + " is out of range"});
    }
    return std::cref((*a)[index]);
}

Result<std::reference_wrapper<const Value>> Value::get(std::string_view key) const {
    const auto* o = std::get_if<Object>(&data_);
    if (o == nullptr) {
        return std::unexpected(Error{ErrorCode::TypeMismatch, "value is not an object"});
    }
    const auto it = o->find(key);
    if (it == o->end()) {
        return std::unexpected(Error{ErrorCode::KeyNotFound,
                                     "no member named '" + std::string(key) + "'"});
    }
    return std::cref(it->second);
}

bool Value::contains(std::string_view key) const noexcept {
    const auto* o = std::get_if<Object>(&data_);
    return o != nullptr && o->find(key) != o->end();
}

Result<void> Value::set(std::string key, Value value) {
    auto* o = std::get_if<Object>(&data_);
    if (o == nullptr) {
        return std::unexpected(Error{ErrorCode::TypeMismatch, "value is not an object"});
    }
    (*o)[std::move(key)] = std::move(value);
    return {};
}

Result<void> Value::push(Value value) {
    auto* a = std::get_if<Array>(&data_);
    if (a == nullptr) {
        return std::unexpected(Error{ErrorCode::TypeMismatch, "value is not an array"});
    }
    a->push_back(std::move(value));
    return {};
}

bool Value::operator==(const Value& other) const {
    return data_ == other.data_;
}

} // namespace TK4CPP::JSON
