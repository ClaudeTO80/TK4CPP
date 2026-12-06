/**
 * @file Json.cpp
 * @brief Public parse/serialize entry points; they forward to the selected backend.
 */
#include "TK4CPP/JSON/Json.h"

#include "Backend.h"

namespace TK4CPP::JSON {

Result<Value> parse(std::string_view text) {
    return detail::backendParse(text);
}

std::string serialize(const Value& value, SerializeOptions options) {
    return detail::backendSerialize(value, options.pretty);
}

std::string_view backend() noexcept {
    return detail::backendName();
}

} // namespace TK4CPP::JSON
