/**
 * @file Backend.h
 * @brief Private interface between TK4CPP::JSON and the parser backend chosen at build time.
 * @details Exactly one of `backend/JsonCppBackend.cpp`, `backend/PicoJsonBackend.cpp` or
 *          `backend/NlohmannBackend.cpp` is compiled into the module. Each implements the functions
 *          declared here. This header is not installed.
 */
#pragma once

#include <string>
#include <string_view>

#include "TK4CPP/JSON/Error.h"
#include "TK4CPP/JSON/Value.h"

namespace TK4CPP::JSON::detail {

/**
 * @brief Parses JSON text with the backend's parser and converts the result to a Value.
 * @param text The complete input document.
 * @return The Value, or ParseError.
 */
Result<Value> backendParse(std::string_view text);

/**
 * @brief Converts a Value to the backend's DOM and writes it as JSON text.
 * @param value The value to write.
 * @param pretty Whether to add line breaks and indentation.
 * @return The JSON text.
 */
std::string backendSerialize(const Value& value, bool pretty);

/**
 * @brief Name of the backend.
 * @return `"jsoncpp"`, `"picojson"` or `"nlohmann"`.
 */
std::string_view backendName() noexcept;

} // namespace TK4CPP::JSON::detail
