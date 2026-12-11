/**
 * @file Error.cpp
 * @brief Implementation of toString(ErrorCode).
 *
 * @see include/TK4CPP/Crypto/Error.h
 */
#include "TK4CPP/Crypto/Error.h"

namespace TK4CPP::Crypto {

/**
 * @details
 * Every enumerator is listed explicitly. The fallback is reached only for values that are not
 * valid ErrorCode enumerators.
 */
std::string_view toString(ErrorCode code) noexcept {
    switch (code) {
        case ErrorCode::OpenSslFailure:    return "OpenSslFailure";
        case ErrorCode::InvalidLength:     return "InvalidLength";
        case ErrorCode::InvalidState:      return "InvalidState";
        case ErrorCode::InvalidKey:        return "InvalidKey";
        case ErrorCode::InvalidFormat:     return "InvalidFormat";
        case ErrorCode::UnsupportedScheme: return "UnsupportedScheme";
    }
    return "Unknown";
}

} // namespace TK4CPP::Crypto
