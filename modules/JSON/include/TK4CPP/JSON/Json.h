/**
 * @file Json.h
 * @brief Parsing and serialization of JSON text with the backend selected at build time.
 *
 * The functions in this header delegate to the backend chosen with `TK4CPP_JSON_BACKEND`:
 * - `JSONCPP`: jsoncpp, compiled into the module.
 * - `PICOJSON`: picojson, header-only.
 *
 * Both backends accept strict RFC 8259 JSON: comments, single quotes, `NaN`/`Infinity` and
 * trailing characters after the top-level value are rejected. Input may be a scalar at the top
 * level. Nesting depth is limited by the backend: jsoncpp rejects documents nested more than
 * 1000 levels; picojson has no such limit, so very deep input can exhaust the stack.
 */
#pragma once

#include <string>
#include <string_view>

#include "TK4CPP/JSON/Error.h"
#include "TK4CPP/JSON/Export.h"
#include "TK4CPP/JSON/Value.h"

namespace TK4CPP::JSON {

/**
 * @brief Options for serialize().
 */
struct TK4CPP_JSON_EXPORT SerializeOptions {
    /**
     * @brief Emit line breaks and indentation.
     * @details The indentation width is backend-defined: 4 spaces with jsoncpp, 2 with picojson.
     *          When false, the output has no whitespace at all.
     */
    bool pretty = false;
};

/**
 * @brief Parses a complete JSON document.
 * @param text The UTF-8 input; it must contain exactly one JSON value, surrounded by optional whitespace.
 * @return The parsed Value, or ParseError with the backend's description of the first problem.
 */
TK4CPP_JSON_EXPORT Result<Value> parse(std::string_view text);

/**
 * @brief Serializes a Value to JSON text.
 * @param value The value to serialize.
 * @param options Formatting options.
 * @return The UTF-8 JSON text. Never fails: non-finite reals are written as `null`.
 */
TK4CPP_JSON_EXPORT std::string serialize(const Value& value, SerializeOptions options = {});

/**
 * @brief Name of the backend this build uses.
 * @return `"jsoncpp"` or `"picojson"`; a static string, never empty.
 */
TK4CPP_JSON_EXPORT std::string_view backend() noexcept;

} // namespace TK4CPP::JSON
