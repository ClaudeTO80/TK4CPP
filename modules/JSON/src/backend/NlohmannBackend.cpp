/**
 * @file NlohmannBackend.cpp
 * @brief nlohmann/json backend of TK4CPP::JSON (compiled when TK4CPP_JSON_BACKEND=NLOHMANN).
 * @details Parsing and writing go through nlohmann::json, which is header-only and vendored in
 *          `3rdParty/nlohmann-json`. Input is read in strict mode: comments and trailing commas are
 *          rejected (the library defaults), and NaN/Infinity are not accepted. Integers are kept as
 *          64-bit values, so they round-trip exactly. Nesting depth is not limited by the library.
 */
#include "../Backend.h"

#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <utility>

#include <nlohmann/json.hpp>

namespace TK4CPP::JSON::detail {
namespace {

/** @brief Largest value representable as std::int64_t, as an unsigned integer. */
constexpr std::uint64_t kMaxInt64AsUnsigned = static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());

/**
 * @brief Converts an nlohmann::json node (and its subtree) to a Value.
 * @param node The node to convert.
 * @return The equivalent Value.
 */
Value fromNlohmann(const ::nlohmann::json& node) {
    if (node.is_null()) {
        return Value{};
    }
    if (node.is_boolean()) {
        return Value{node.get<bool>()};
    }
    // is_number_integer() is also true for unsigned values, so the unsigned case must be tested first.
    if (node.is_number_unsigned()) {
        const auto u = node.get<std::uint64_t>();
        if (u <= kMaxInt64AsUnsigned) {
            return Value{static_cast<std::int64_t>(u)};
        }
        // Above INT64_MAX there is no Integer representation; every backend uses Real here.
        return Value{static_cast<double>(u)};
    }
    if (node.is_number_integer()) {
        return Value{node.get<std::int64_t>()};
    }
    if (node.is_number_float()) {
        return Value{node.get<double>()};
    }
    if (node.is_string()) {
        return Value{node.get<std::string>()};
    }
    if (node.is_array()) {
        Value::Array items;
        items.reserve(node.size());
        for (const auto& child : node) {
            items.push_back(fromNlohmann(child));
        }
        return Value{std::move(items)};
    }
    Value::Object members;
    for (const auto& [key, child] : node.items()) {
        members.insert_or_assign(key, fromNlohmann(child));
    }
    return Value{std::move(members)};
}

/**
 * @brief Converts a Value (and its subtree) to an nlohmann::json node.
 * @details Non-finite reals become null so that the output is always valid JSON.
 * @param value The value to convert.
 * @return The equivalent nlohmann::json node.
 */
::nlohmann::json toNlohmann(const Value& value) {
    switch (value.type()) {
        case Value::Type::Null:
            return ::nlohmann::json(nullptr);
        case Value::Type::Bool:
            return ::nlohmann::json(value.asBool().value());
        case Value::Type::Integer:
            return ::nlohmann::json(value.asInt64().value());
        case Value::Type::Real: {
            const double d = value.asDouble().value();
            return std::isfinite(d) ? ::nlohmann::json(d) : ::nlohmann::json(nullptr);
        }
        case Value::Type::String:
            return ::nlohmann::json(value.asString().value());
        case Value::Type::Array: {
            ::nlohmann::json out = ::nlohmann::json::array();
            const auto items = value.asArray(); // named: keeps the reference alive for the loop
            for (const auto& child : items->get()) {
                out.push_back(toNlohmann(child));
            }
            return out;
        }
        case Value::Type::Object: {
            ::nlohmann::json out = ::nlohmann::json::object();
            const auto members = value.asObject();
            for (const auto& [key, child] : members->get()) {
                out[key] = toNlohmann(child);
            }
            return out;
        }
    }
    return ::nlohmann::json(nullptr);
}

} // namespace

Result<Value> backendParse(std::string_view text) {
    const char* begin = text.data();
    const char* end = begin + text.size();
    try {
        const ::nlohmann::json root = ::nlohmann::json::parse(begin, end);
        return fromNlohmann(root);
    } catch (const ::nlohmann::json::exception& e) {
        return std::unexpected(Error{ErrorCode::ParseError, e.what()});
    }
}

std::string backendSerialize(const Value& value, bool pretty) {
    const ::nlohmann::json root = toNlohmann(value);
    // Invalid UTF-8 in a string would make dump() throw; serialize() never fails, so such bytes
    // are replaced with U+FFFD instead.
    constexpr auto kReplace = ::nlohmann::json::error_handler_t::replace;
    return pretty ? root.dump(4, ' ', false, kReplace) : root.dump(-1, ' ', false, kReplace);
}

std::string_view backendName() noexcept {
    return "nlohmann";
}

} // namespace TK4CPP::JSON::detail
