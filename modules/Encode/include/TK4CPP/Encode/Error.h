/**
 * @file Error.h
 * @brief Error type shared by all TK4CPP::Encode codecs.
 *
 * Every fallible operation of the module reports failure through
 * `std::expected<T, Error>`. An Error carries a machine-readable ErrorCode, a
 * zero-based position and an optional free-text detail.
 *
 * @par Position semantics
 *  - Character-level errors (InvalidCharacter, InvalidPercentEncoding,
 *    NonZeroTrailingBits, most InvalidPadding): zero-based offset of the offending
 *    character, counted from the first character given to the codec.
 *  - InvalidLength and end-of-input InvalidPadding: offset at which the input ended.
 *  - IoError: number of input bytes consumed when the failure was detected.
 *
 * @par References
 *  - [RFC 4648](https://www.rfc-editor.org/rfc/rfc4648) (Base64 and base64url).
 *  - [RFC 3986](https://www.rfc-editor.org/rfc/rfc3986) (percent-encoding).
 */
#pragma once

#include <cstddef>
#include <string>
#include <string_view>

/**
 * @namespace TK4CPP::Encode
 * @brief Encoding codecs (Base64, percent-encoding), their error type and the stream, file and folder layer.
 *
 * Public classes: Base64, UrlEncoding, StreamCodec (CRTP base), Error, ErrorCode.
 * The namespace `TK4CPP::Encode::detail` holds type-erasure helpers that are not part of the API.
 */
namespace TK4CPP::Encode {

/**
 * @brief Reason why an encode/decode operation failed.
 *
 * The enumeration is shared by all codecs of the module. Base64 produces
 * InvalidCharacter, InvalidLength, InvalidPadding and NonZeroTrailingBits;
 * UrlEncoding produces InvalidPercentEncoding; the stream, file and folder
 * operations produce IoError (and may forward any decoding code).
 *
 * @sa toString(ErrorCode), Error
 */
enum class ErrorCode {
    InvalidCharacter,       ///< A character outside the expected alphabet was found.
                            ///< Base64 only: any byte that is neither a symbol of the selected alphabet, a `=` nor skipped whitespace.
    InvalidLength,          ///< The number of significant symbols is impossible (e.g. Base64 length % 4 == 1).
                            ///< Base64 only; reported at the end of the input, with position equal to the input length.
    InvalidPadding,         ///< Padding is missing, superfluous, misplaced or not allowed by the policy.
                            ///< Base64 only; see Base64::Padding for the exact rules.
    NonZeroTrailingBits,    ///< Unused trailing bits are not zero (only reported in strict mode).
                            ///< Base64 only, and only when Base64::Options::strictTrailingBits is set.
    InvalidPercentEncoding, ///< A '%' is not followed by two hexadecimal digits.
                            ///< UrlEncoding only; the position is the offset of the offending '%'.
    IoError                 ///< A stream, file or folder operation failed (see Error::detail).
                            ///< Never produced by the in-memory codec functions.
};

/**
 * @brief Returns a short, stable, human readable name for an error code.
 * @param code The error code.
 * @return A string view with static storage duration. Values outside the
 *         enumeration (which cannot be created with valid code) map to `"unknown error"`.
 * @note The returned names are part of the message format used by Error::message().
 */
[[nodiscard]] constexpr std::string_view toString(ErrorCode code) noexcept {
    switch (code) {
        case ErrorCode::InvalidCharacter:       return "invalid character";
        case ErrorCode::InvalidLength:          return "invalid length";
        case ErrorCode::InvalidPadding:         return "invalid padding";
        case ErrorCode::NonZeroTrailingBits:    return "non-zero trailing bits";
        case ErrorCode::InvalidPercentEncoding: return "invalid percent-encoding";
        case ErrorCode::IoError:                return "I/O error";
    }
    return "unknown error";
}

/**
 * @brief Describes a failure.
 *
 * Returned as the error alternative of `std::expected` by every fallible
 * function of the module. Two errors compare equal when code, position and
 * detail are all equal.
 *
 * @code
 * auto r = TK4CPP::Encode::Base64::decodeDefault("Zm9v!");
 * if (!r) {
 *     std::string text = r.error().message(); // "invalid character at offset 4"
 * }
 * @endcode
 */
struct Error {
    ErrorCode   code{ErrorCode::InvalidCharacter}; ///< What went wrong.
    std::size_t position{0};                       ///< Zero-based offset in the input where the problem was detected
                                                   ///< (for ErrorCode::IoError: number of input bytes consumed so far).
    std::string detail{};                          ///< Optional free text, e.g. the offending path for I/O errors.

    /**
     * @brief Builds a printable description such as `"invalid character at offset 7"`.
     *
     * If detail is not empty it is appended as `": <detail>"`.
     * @return The message; never empty.
     * @note The text is produced with toString(); it is intended for humans and may change wording.
     */
    [[nodiscard]] std::string message() const {
        std::string out{toString(code)};
        out += " at offset ";
        out += std::to_string(position);
        if (!detail.empty()) {
            out += ": ";
            out += detail;
        }
        return out;
    }

    /**
     * @brief Member-wise equality of code, position and detail (defaulted operator).
     * @return `true` if all three members are equal.
     */
    [[nodiscard]] friend bool operator==(const Error&, const Error&) = default;
};

} // namespace TK4CPP::Encode
