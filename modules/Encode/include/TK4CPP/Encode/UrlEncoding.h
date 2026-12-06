/**
 * @file UrlEncoding.h
 * @brief Percent-encoding (RFC 3986) and `application/x-www-form-urlencoded` encoding.
 *
 * @par Algorithm reference
 * Every byte \f$ b \f$ of the input is either copied unchanged (unreserved set, plus
 * `/` in Path mode) or written as a triplet `%XY`, where \f$ X \f$ and \f$ Y \f$ are
 * the upper-case hexadecimal digits of the high and low nibble:
 *
 * \f[ b = 16 \cdot \left\lfloor \frac{b}{16} \right\rfloor + (b \bmod 16) \f]
 *
 * With \f$ n \f$ input bytes of which \f$ e \f$ are written as triplets, the output
 * length is (Component and Path modes):
 *
 * \f[ |\text{out}| = n + 2e \f]
 *
 * In Form mode a space is written as the single character `+` and is not counted
 * in \f$ e \f$. Decoding is the inverse: a text of length \f$ L \f$ containing
 * \f$ t \f$ valid triplets decodes to \f$ L - 2t \f$ bytes.
 *
 * @par References
 *  - [RFC 3986, section 2.3](https://www.rfc-editor.org/rfc/rfc3986#section-2.3) (unreserved characters).
 *  - [RFC 3986, section 2.1](https://www.rfc-editor.org/rfc/rfc3986#section-2.1) (percent-encoding).
 *
 * @note Form mode follows the `+` for space convention of `application/x-www-form-urlencoded`
 *       but keeps the RFC 3986 unreserved set; it is not a full implementation of that media type.
 */
#pragma once

#include <TK4CPP/Encode/Error.h>
#include <TK4CPP/Encode/Io.h>

#include <cstddef>
#include <expected>
#include <span>
#include <string>
#include <string_view>

namespace TK4CPP::Encode {

/**
 * @brief URL percent-encoding codec.
 *
 * Operates on raw bytes: input is never reinterpreted or converted, so UTF-8
 * text is encoded byte by byte (e.g. `é` becomes `%C3%A9`). Encoding always
 * emits upper-case hexadecimal digits; decoding accepts both cases.
 *
 * The static functions cover strings and byte arrays. An instance (which only
 * carries a Mode) adds incremental processing (Encoder / Decoder) and, through
 * StreamCodec, streams, files and folders.
 *
 * @code
 * using namespace TK4CPP::Encode;
 * UrlEncoding::encode("a b&c");                                  // "a%20b%26c"
 * UrlEncoding::encode("a b", UrlEncoding::Mode::Form);           // "a+b"
 * auto r = UrlEncoding::decode("a%20b");                         // "a b"
 * UrlEncoding{UrlEncoding::Mode::Form}.encodeFile("in.txt", "out.txt");
 * @endcode
 */
class UrlEncoding : public StreamCodec<UrlEncoding> {
public:
    /**
     * @brief Selects which characters are left untouched and how space is handled.
     *
     * The three modes share the same unreserved set; they differ in `/` and in space.
     */
    enum class Mode {
        /**
         * Query/fragment component: only the RFC 3986 unreserved set
         * (`A-Z a-z 0-9 - . _ ~`) is kept. Space is `%20`. `+` is a literal plus when decoding.
         */
        Component,
        /**
         * Path: like Component, but `/` is also kept so that path separators survive.
         */
        Path,
        /**
         * HTML forms (`application/x-www-form-urlencoded`): like Component,
         * but space is written as `+` and `+` is decoded as space.
         */
        Form
    };

    /**
     * @brief Incremental encoder (stateless apart from the mode; chunks may be split anywhere).
     *
     * Each byte is handled independently, so the output of several update() calls
     * is the concatenation of the outputs for the chunks.
     *
     * @par Algorithm (update, per byte b)
     * -# If `isUnreserved(b, mode)`: append `b` unchanged.
     * -# Otherwise, if the mode is Form and `b` is a space: append `+`.
     * -# Otherwise append `%`, then the upper-case digit of \f$ \lfloor b/16 \rfloor \f$, then the digit of \f$ b \bmod 16 \f$.
     *
     * @par Complexity
     * O(n) time and O(1) extra memory for n input bytes (apart from the output).
     */
    class Encoder {
    public:
        /**
         * @brief Creates an encoder for the given mode.
         * @param mode Encoding flavour.
         */
        explicit Encoder(Mode mode) noexcept : m_mode(mode) {}

        /**
         * @brief Encodes a chunk.
         *
         * @param data Bytes to encode; may be empty.
         * @param out  Receives (appends) the encoded characters.
         * @note Cannot fail.
         */
        void update(std::span<const std::byte> data, std::string& out) const;

        /**
         * @brief Does nothing (kept for the common codec interface).
         * @param out Unused.
         */
        void finish(std::string& out) const noexcept { (void)out; }

    private:
        /// Encoding flavour, fixed at construction.
        Mode m_mode;
    };

    /**
     * @brief Incremental decoder.
     *
     * A `%XX` sequence may be split across chunks; the decoder buffers the
     * incomplete part. Error offsets are relative to the first character given
     * since construction or the last finish().
     *
     * @par State machine
     * @dot
     * digraph UrlDecode {
     *   rankdir=LR;
     *   node [shape=ellipse, fontsize=10];
     *   S0 [label="State 0: plain"];
     *   S1 [label="State 1: after '%'"];
     *   S2 [label="State 2: after '%' and a high digit"];
     *   E  [label="Error InvalidPercentEncoding at percentPos", shape=box, style=filled, fillcolor=mistyrose];
     *   S0 -> S1 [label="'%' : percentPos = position"];
     *   S0 -> S0 [label="'+' in Form mode: emit space"];
     *   S0 -> S0 [label="any other byte: emit as is"];
     *   S1 -> S2 [label="hex digit: high = value"];
     *   S1 -> E  [label="not a hex digit"];
     *   S2 -> S0 [label="hex digit: emit (high << 4) | low"];
     *   S2 -> E  [label="not a hex digit"];
     *   E  -> S0 [label="state reset", style=dashed];
     * }
     * @enddot
     *
     * @par Algorithm (update, per character c at position p)
     * -# In state 0: `%` moves to state 1 and records \f$ p \f$; `+` in Form mode emits a space;
     *    any other character is emitted.
     * -# In state 1: a hex digit is stored as the high nibble and the state becomes 2; any other character fails.
     * -# In state 2: a hex digit completes the byte \f$ 16h + l \f$, which is emitted, and the state returns to 0;
     *    any other character fails.
     * -# A failure returns InvalidPercentEncoding at the recorded `%` position, sets the state to 0 and stops the call.
     *
     * @par Algorithm (finish)
     * -# If the state is not 0, fail with InvalidPercentEncoding at the recorded `%` position.
     * -# Reset the state and the offset.
     *
     * @par Complexity
     * O(n) time for n characters; O(1) state. Bytes are appended one at a time.
     *
     * @warning Unlike Base64::Decoder, an error is not latched. The failing call does not advance
     *          the offset counter, so calling update() again after an error continues with positions
     *          measured from the previous base. Call finish() to reset before reuse.
     */
    class Decoder {
    public:
        /**
         * @brief Creates a decoder for the given mode.
         * @param mode Decoding flavour.
         */
        explicit Decoder(Mode mode) noexcept : m_mode(mode) {}

        /**
         * @brief Decodes a chunk.
         *
         * Bytes decoded before a failure remain appended to `out`.
         *
         * @param text Encoded characters; may be empty.
         * @param out  Receives (appends) the decoded bytes.
         * @return Success, or InvalidPercentEncoding with the offset of the offending `%`.
         */
        [[nodiscard]] std::expected<void, Error> update(std::string_view text, std::string& out);

        /**
         * @brief Signals the end of the input; fails if a `%` sequence is incomplete.
         *
         * @param out Unused (kept for the common codec interface).
         * @return Success or Error. The decoder is reset in both cases.
         * @post The state is 0 and the offset is 0.
         */
        [[nodiscard]] std::expected<void, Error> finish(std::string& out);

    private:
        /// Decoding flavour, fixed at construction.
        Mode        m_mode;
        int         m_state{0};       ///< 0 = plain, 1 = after '%', 2 = after '%' and the first hex digit.
        int         m_high{0};        ///< Value of the first hex digit when m_state == 2.
        std::size_t m_percentPos{0};  ///< Offset of the pending '%'.
        std::size_t m_offset{0};      ///< Characters consumed so far.
    };

    /** @brief Creates a codec using Mode::Component. */
    constexpr UrlEncoding() noexcept = default;

    /**
     * @brief Creates a codec using the given mode for the incremental/stream/file API.
     * @param mode Encoding and decoding flavour.
     */
    explicit constexpr UrlEncoding(Mode mode) noexcept : m_mode(mode) {}

    /**
     * @brief Returns the mode of this codec.
     * @return The mode given at construction.
     */
    [[nodiscard]] constexpr Mode mode() const noexcept { return m_mode; }

    /**
     * @brief Creates an incremental encoder configured like this codec.
     * @return A new Encoder with this codec's mode.
     */
    [[nodiscard]] Encoder makeEncoder() const noexcept { return Encoder{m_mode}; }

    /**
     * @brief Creates an incremental decoder configured like this codec.
     * @return A new Decoder with this codec's mode.
     */
    [[nodiscard]] Decoder makeDecoder() const noexcept { return Decoder{m_mode}; }

    /**
     * @brief Suffix used by encodeFolder()/decodeFolder() when none is given: `.urlenc`.
     * @return The suffix, with static storage duration.
     */
    [[nodiscard]] static constexpr std::string_view defaultFileSuffix() noexcept { return ".urlenc"; }

    /**
     * @brief Percent-encodes a string.
     *
     * Every byte is treated independently; the NUL byte is encoded as `%00`.
     * @param input Raw bytes to encode.
     * @param mode  Encoding flavour, Mode::Component by default.
     * @return The encoded text. Encoding cannot fail.
     */
    [[nodiscard]] static std::string encode(std::string_view input, Mode mode = Mode::Component);

    /**
     * @brief Percent-encodes a byte array.
     * @param input Raw bytes to encode.
     * @param mode  Encoding flavour, Mode::Component by default.
     * @return The encoded text. Encoding cannot fail.
     */
    [[nodiscard]] static std::string encode(std::span<const std::byte> input, Mode mode = Mode::Component);

    /**
     * @brief Percent-encodes any contiguous range of bytes.
     * @tparam R A ByteRange type.
     * @param range Raw bytes to encode.
     * @param mode  Encoding flavour, Mode::Component by default.
     * @return The encoded text. Encoding cannot fail.
     * @see ByteRange
     */
    template <ByteRange R>
    [[nodiscard]] static std::string encode(const R& range, Mode mode = Mode::Component) {
        return encode(asBytes(range), mode);
    }

    /**
     * @brief Decodes percent-encoded text.
     *
     * A `%` must be followed by exactly two hexadecimal digits. In Mode::Form
     * `+` is translated to a space. Every other byte is copied unchanged, so
     * the function does not validate that the result is well-formed UTF-8.
     *
     * @param input Encoded text.
     * @param mode  Decoding flavour, Mode::Component by default.
     * @return The decoded bytes, or Error with ErrorCode::InvalidPercentEncoding
     *         and the offset of the offending `%`.
     * @note Decoding a valid text of length \f$ L \f$ with \f$ t \f$ triplets yields \f$ L - 2t \f$ bytes.
     */
    [[nodiscard]] static std::expected<std::string, Error> decode(std::string_view input, Mode mode = Mode::Component);

    /**
     * @brief Tells whether a byte is copied verbatim by encode().
     *
     * The unreserved set is `A-Z`, `a-z`, `0-9`, `-`, `.`, `_`, `~`, as in RFC 3986 section 2.3.
     * In Mode::Path the character `/` is additionally kept. Mode::Form uses the same set as Component.
     *
     * @param c    Byte to test.
     * @param mode Encoding flavour.
     * @return `true` if the byte is not escaped.
     * @note Constant expression; does not depend on locale.
     */
    [[nodiscard]] static constexpr bool isUnreserved(char c, Mode mode = Mode::Component) noexcept {
        const bool alnum = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
        if (alnum || c == '-' || c == '.' || c == '_' || c == '~') {
            return true;
        }
        return mode == Mode::Path && c == '/';
    }

private:
    /// Mode of this codec; Component by default.
    Mode m_mode{Mode::Component};
};

} // namespace TK4CPP::Encode
