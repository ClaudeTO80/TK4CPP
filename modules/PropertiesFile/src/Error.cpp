/**
 * @file Error.cpp
 * @brief Implementation of toString(ErrorCode) for TK4CPP::PropertiesFile.
 */
#include "TK4CPP/PropertiesFile/Error.h"

namespace TK4CPP::PropertiesFile {

std::string_view toString(ErrorCode code) noexcept {
    switch (code) {
        case ErrorCode::IoError:         return "IoError";
        case ErrorCode::ParseError:      return "ParseError";
        case ErrorCode::InvalidKey:      return "InvalidKey";
        case ErrorCode::KeyNotFound:     return "KeyNotFound";
        case ErrorCode::ConversionError: return "ConversionError";
    }
    return "UnknownError";
}

} // namespace TK4CPP::PropertiesFile
