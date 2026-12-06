/**
 * @file JsonCppBackend.cpp
 * @brief jsoncpp backend of TK4CPP::JSON (compiled when TK4CPP_JSON_BACKEND=JSONCPP).
 * @details Parsing and writing go through jsoncpp's CharReader and StreamWriter. Input is read in
 *          strict mode: comments, special floats, dropped null placeholders and duplicate keys are
 *          rejected or disabled, and the nesting depth is capped by jsoncpp's stack limit (1000).
 *          Duplicate keys are accepted here (last one wins) to match the picojson backend.
 */
#include "../Backend.h"

#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <sstream>
#include <string>
#include <utility>

#include <json/json.h>

namespace TK4CPP::JSON::detail {
namespace {

constexpr std::int64_t kMaxInt64 = std::numeric_limits<std::int64_t>::max();

/**
 * @brief Converts a jsoncpp node (and its subtree) to a Value.
 * @param node The node to convert.
 * @return The equivalent Value.
 */
Value fromJsonCpp(const ::Json::Value& node) {
    switch (node.type()) {
        case ::Json::nullValue:
            return Value{};
        case ::Json::booleanValue:
            return Value{node.asBool()};
        case ::Json::intValue:
            return Value{static_cast<std::int64_t>(node.asInt64())};
        case ::Json::uintValue: {
            const auto u = node.asUInt64();
            if (u <= static_cast<std::uint64_t>(kMaxInt64)) {
                return Value{static_cast<std::int64_t>(u)};
            }
            // Above INT64_MAX there is no Integer representation; both backends use Real here.
            return Value{static_cast<double>(u)};
        }
        case ::Json::realValue:
            return Value{node.asDouble()};
        case ::Json::stringValue:
            return Value{node.asString()};
        case ::Json::arrayValue: {
            Value::Array items;
            items.reserve(node.size());
            for (const auto& child : node) {
                items.push_back(fromJsonCpp(child));
            }
            return Value{std::move(items)};
        }
        case ::Json::objectValue: {
            Value::Object members;
            for (auto it = node.begin(); it != node.end(); ++it) {
                members.insert_or_assign(std::string(it.name()), fromJsonCpp(*it));
            }
            return Value{std::move(members)};
        }
    }
    return Value{};
}

/**
 * @brief Converts a Value (and its subtree) to a jsoncpp node.
 * @details Non-finite reals become null so that the output is always valid JSON.
 * @param value The value to convert.
 * @return The equivalent jsoncpp node.
 */
::Json::Value toJsonCpp(const Value& value) {
    switch (value.type()) {
        case Value::Type::Null:
            return ::Json::Value{};
        case Value::Type::Bool:
            return ::Json::Value{value.asBool().value()};
        case Value::Type::Integer:
            return ::Json::Value{static_cast<::Json::Int64>(value.asInt64().value())};
        case Value::Type::Real: {
            const double d = value.asDouble().value();
            return std::isfinite(d) ? ::Json::Value{d} : ::Json::Value{};
        }
        case Value::Type::String:
            return ::Json::Value{value.asString().value()};
        case Value::Type::Array: {
            ::Json::Value out(::Json::arrayValue);
            const auto items = value.asArray(); // named: keeps the reference alive for the loop
            for (const auto& child : items->get()) {
                out.append(toJsonCpp(child));
            }
            return out;
        }
        case Value::Type::Object: {
            ::Json::Value out(::Json::objectValue);
            const auto members = value.asObject();
            for (const auto& [key, child] : members->get()) {
                out[key] = toJsonCpp(child);
            }
            return out;
        }
    }
    return ::Json::Value{};
}

} // namespace

Result<Value> backendParse(std::string_view text) {
    ::Json::CharReaderBuilder builder;
    // Strict RFC 8259 input. jsoncpp's defaults accept trailing commas, so they are switched off explicitly.
    builder["allowComments"] = false;
    builder["allowTrailingCommas"] = false;
    builder["strictRoot"] = false;
    builder["allowDroppedNullPlaceholders"] = false;
    builder["allowNumericKeys"] = false;
    builder["allowSingleQuotes"] = false;
    builder["allowSpecialFloats"] = false;
    builder["failIfExtra"] = true;
    builder["rejectDupKeys"] = false;

    const std::unique_ptr<::Json::CharReader> reader(builder.newCharReader());
    ::Json::Value root;
    std::string errors;
    const char* begin = text.data();
    const char* end = begin + text.size();
    try {
        if (!reader->parse(begin, end, &root, &errors)) {
            return std::unexpected(Error{ErrorCode::ParseError, errors});
        }
    } catch (const std::exception& e) {
        // jsoncpp reports its nesting limit (stackLimit) by throwing instead of returning false.
        return std::unexpected(Error{ErrorCode::ParseError, e.what()});
    }
    return fromJsonCpp(root);
}

std::string backendSerialize(const Value& value, bool pretty) {
    ::Json::StreamWriterBuilder builder;
    builder["indentation"] = pretty ? std::string("    ") : std::string();
    builder["emitUTF8"] = true;
    builder["dropNullPlaceholders"] = false;
    builder["enableYAMLCompatibility"] = false;

    const std::unique_ptr<::Json::StreamWriter> writer(builder.newStreamWriter());
    std::ostringstream out;
    writer->write(toJsonCpp(value), &out);
    return out.str();
}

std::string_view backendName() noexcept {
    return "jsoncpp";
}

} // namespace TK4CPP::JSON::detail
