/**
 * @file PicoJsonBackend.cpp
 * @brief picojson backend of TK4CPP::JSON (compiled when TK4CPP_JSON_BACKEND=PICOJSON).
 * @details picojson stores every number as `double`. Parsed numbers that are integral and within
 *          the exact range of `double` (|x| <= 2^53) become Integer values; all other numbers are
 *          Real. The `PICOJSON_USE_INT64` extension is not enabled, so integers above 2^53 lose
 *          precision on this backend. Nesting depth is not limited by picojson.
 */
#include "../Backend.h"

#include <cmath>
#include <cstdint>
#include <string>
#include <utility>

#include <picojson.h>

namespace TK4CPP::JSON::detail {
namespace {

/** @brief Largest magnitude up to which every integer is exactly representable as double (2^53). */
constexpr double kMaxExactInteger = 9007199254740992.0;

/**
 * @brief Converts a picojson node (and its subtree) to a Value.
 * @param node The node to convert.
 * @return The equivalent Value.
 */
Value fromPicojson(const picojson::value& node) {
    if (node.is<picojson::null>()) {
        return Value{};
    }
    if (node.is<bool>()) {
        return Value{node.get<bool>()};
    }
    if (node.is<double>()) {
        const double d = node.get<double>();
        if (std::isfinite(d) && std::trunc(d) == d && std::fabs(d) <= kMaxExactInteger) {
            return Value{static_cast<std::int64_t>(d)};
        }
        return Value{d};
    }
    if (node.is<std::string>()) {
        return Value{node.get<std::string>()};
    }
    if (node.is<picojson::array>()) {
        Value::Array items;
        items.reserve(node.get<picojson::array>().size());
        for (const auto& child : node.get<picojson::array>()) {
            items.push_back(fromPicojson(child));
        }
        return Value{std::move(items)};
    }
    Value::Object members;
    for (const auto& [key, child] : node.get<picojson::object>()) {
        members.insert_or_assign(key, fromPicojson(child));
    }
    return Value{std::move(members)};
}

/**
 * @brief Converts a Value (and its subtree) to a picojson node.
 * @details Non-finite reals become null so that the output is always valid JSON.
 * @param value The value to convert.
 * @return The equivalent picojson node.
 */
picojson::value toPicojson(const Value& value) {
    switch (value.type()) {
        case Value::Type::Null:
            return picojson::value{};
        case Value::Type::Bool:
            return picojson::value{value.asBool().value()};
        case Value::Type::Integer:
            return picojson::value{static_cast<double>(value.asInt64().value())};
        case Value::Type::Real: {
            const double d = value.asDouble().value();
            return std::isfinite(d) ? picojson::value{d} : picojson::value{};
        }
        case Value::Type::String:
            return picojson::value{value.asString().value()};
        case Value::Type::Array: {
            picojson::array out;
            const auto items = value.asArray(); // named: keeps the reference alive for the loop
            for (const auto& child : items->get()) {
                out.push_back(toPicojson(child));
            }
            return picojson::value{out};
        }
        case Value::Type::Object: {
            picojson::object out;
            const auto members = value.asObject();
            for (const auto& [key, child] : members->get()) {
                out.insert_or_assign(key, toPicojson(child));
            }
            return picojson::value{out};
        }
    }
    return picojson::value{};
}

} // namespace

Result<Value> backendParse(std::string_view text) {
    picojson::value root;
    std::string error;
    const char* begin = text.data();
    const char* end = begin + text.size();
    const char* stop = picojson::parse(root, begin, end, &error);
    if (!error.empty()) {
        return std::unexpected(Error{ErrorCode::ParseError, error});
    }
    // picojson stops right after the top-level value and does not complain about what follows it.
    // Only JSON whitespace may follow; anything else is an error.
    while (stop != end && (*stop == ' ' || *stop == '\t' || *stop == '\n' || *stop == '\r')) {
        ++stop;
    }
    if (stop != end) {
        return std::unexpected(Error{ErrorCode::ParseError,
                                     "unexpected characters after the top-level value"});
    }
    return fromPicojson(root);
}

std::string backendSerialize(const Value& value, bool pretty) {
    return toPicojson(value).serialize(pretty);
}

std::string_view backendName() noexcept {
    return "picojson";
}

} // namespace TK4CPP::JSON::detail
