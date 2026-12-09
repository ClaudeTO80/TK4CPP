/**
 * @file DB.cpp
 * @brief Backend-independent part of TK4CPP::DB: error names, argument checks and the connect() factory.
 */
#include "TK4CPP/DB/DB.h"

#include "Backend.h"

namespace TK4CPP::DB {

std::string_view toString(ErrorCode code) noexcept {
    switch (code) {
        case ErrorCode::InvalidArgument:   return "InvalidArgument";
        case ErrorCode::ConnectionFailed:  return "ConnectionFailed";
        case ErrorCode::NotConnected:      return "NotConnected";
        case ErrorCode::QueryFailed:       return "QueryFailed";
        case ErrorCode::TransactionFailed: return "TransactionFailed";
        case ErrorCode::IoError:           return "IoError";
        case ErrorCode::FormatError:       return "FormatError";
        case ErrorCode::ConversionError:   return "ConversionError";
    }
    return "Unknown";
}

Result<std::unique_ptr<IConnection>> connect(const ConnectionSettings& settings) {
    if (settings.driver.empty()) {
        return std::unexpected(Error{ErrorCode::InvalidArgument, "the driver name is empty"});
    }
    return detail::backendConnect(settings);
}

std::string_view backend() noexcept {
    return detail::backendName();
}

} // namespace TK4CPP::DB
