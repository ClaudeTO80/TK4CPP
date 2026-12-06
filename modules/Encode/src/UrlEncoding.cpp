/**
 * @file UrlEncoding.cpp
 * @brief Implementation of TK4CPP::Encode::UrlEncoding.
 *
 * The encoder and the decoder are described, with their algorithms, in UrlEncoding.h.
 */
#include <TK4CPP/Encode/UrlEncoding.h>

namespace TK4CPP::Encode {

namespace {

/** @brief Upper-case hexadecimal digits, indexed by a nibble value 0-15. */
constexpr char kHexDigits[] = "0123456789ABCDEF";

/**
 * @brief Converts a hexadecimal digit (either case) to its value, or -1 if it is not one.
 * @param c Character to convert.
 * @return 0-15 for `0-9`, `A-F` and `a-f`; -1 otherwise.
 */
constexpr int hexValue(char c) noexcept {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

} // namespace

// ---------------------------------------------------------------------------
// Encoder / Decoder
// ---------------------------------------------------------------------------

/**
 * @brief Encodes a chunk byte by byte.
 *
 * @par Algorithm
 * For each byte: copy it if unreserved; in Form mode write `+` for a space;
 * otherwise write `%`, the high nibble and the low nibble as upper-case digits.
 * @par Complexity
 * O(n) time, O(1) extra memory.
 */
void UrlEncoding::Encoder::update(std::span<const std::byte> data, std::string& out) const {
    for (const std::byte b : data) {
        const auto byte = std::to_integer<unsigned char>(b);
        const char c = static_cast<char>(byte);
        if (isUnreserved(c, m_mode)) {
            out += c;
        } else if (m_mode == Mode::Form && c == ' ') {
            out += '+';
        } else {
            out += '%';
            out += kHexDigits[byte >> 4];
            out += kHexDigits[byte & 0x0F];
        }
    }
}

/**
 * @brief Decodes a chunk with the three-state machine described in UrlEncoding.h.
 *
 * @par Algorithm
 * -# State 0: `%` starts an escape (record its position); in Form mode `+` becomes a space; other bytes are copied.
 * -# State 1: the first escape digit is stored as the high nibble; a non-hex character fails at the `%` position.
 * -# State 2: the second digit completes the byte \f$ 16h + l \f$ and returns to state 0; a non-hex character fails.
 * -# Offsets are `m_offset + i`; on success `m_offset` advances by the chunk length.
 */
std::expected<void, Error> UrlEncoding::Decoder::update(std::string_view text, std::string& out) {
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        const std::size_t position = m_offset + i;

        switch (m_state) {
            case 0:
                if (c == '%') {
                    m_state = 1;
                    m_percentPos = position;
                } else if (m_mode == Mode::Form && c == '+') {
                    out += ' ';
                } else {
                    out += c;
                }
                break;
            case 1: {
                const int high = hexValue(c);
                if (high < 0) {
                    const Error error{ErrorCode::InvalidPercentEncoding, m_percentPos, {}};
                    m_state = 0;
                    return std::unexpected(error);
                }
                m_high = high;
                m_state = 2;
                break;
            }
            default: {
                const int low = hexValue(c);
                if (low < 0) {
                    const Error error{ErrorCode::InvalidPercentEncoding, m_percentPos, {}};
                    m_state = 0;
                    return std::unexpected(error);
                }
                out += static_cast<char>((m_high << 4) | low);
                m_state = 0;
                break;
            }
        }
    }
    m_offset += text.size();
    return {};
}

/**
 * @brief Ends the input; an unfinished escape is an error.
 *
 * @par Algorithm
 * If the state is not 0, return InvalidPercentEncoding at the pending `%`.
 * Then reset the state and the offset in every case.
 */
std::expected<void, Error> UrlEncoding::Decoder::finish(std::string& /*out*/) {
    std::expected<void, Error> result;
    if (m_state != 0) {
        result = std::unexpected(Error{ErrorCode::InvalidPercentEncoding, m_percentPos, {}});
    }
    m_state = 0;
    m_offset = 0;
    return result;
}

// ---------------------------------------------------------------------------
// One-shot API
// ---------------------------------------------------------------------------

std::string UrlEncoding::encode(std::span<const std::byte> input, Mode mode) {
    std::string out;
    out.reserve(input.size()); // lower bound; escapes will grow it
    Encoder{mode}.update(input, out);
    return out;
}

std::string UrlEncoding::encode(std::string_view input, Mode mode) {
    return encode(std::as_bytes(std::span{input.data(), input.size()}), mode);
}

/**
 * @brief Decodes percent-encoded text in one pass.
 *
 * Runs one Decoder over the input and then its finish(); the first error is returned.
 * On error the partial output is discarded.
 */
std::expected<std::string, Error> UrlEncoding::decode(std::string_view input, Mode mode) {
    std::string out;
    out.reserve(input.size());
    Decoder decoder{mode};
    if (auto r = decoder.update(input, out); !r) {
        return std::unexpected(std::move(r.error()));
    }
    if (auto r = decoder.finish(out); !r) {
        return std::unexpected(std::move(r.error()));
    }
    return out;
}

} // namespace TK4CPP::Encode
