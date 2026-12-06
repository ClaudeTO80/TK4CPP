/**
 * @file Base64.h
 * @brief Base64 encoding and decoding (RFC 4648 and MIME line wrapping).
 *
 * @par Algorithm reference
 * Input bytes are read in groups of three (24 bits). Each group is written as
 * four 6-bit symbols. A short final group (one or two bytes) is zero-filled
 * to 24 bits and written with two or three significant symbols, followed by
 * `=` padding when the policy asks for it.
 *
 * The formulas used by the implementation, for \f$ n \f$ input bytes and
 * \f$ s \f$ significant input symbols:
 *
 * \f[ L_{\text{pad}}(n) = 4 \left\lceil \frac{n}{3} \right\rceil \f]
 * \f[ L_{\text{nopad}}(n) = \left\lceil \frac{4n}{3} \right\rceil = \left\lfloor \frac{4n + 2}{3} \right\rfloor \f]
 * \f[ B(s) = \left\lfloor \frac{6s}{8} \right\rfloor \f]
 *
 * where \f$ L_{\text{pad}} \f$ is the output length with padding, \f$ L_{\text{nopad}} \f$
 * without it, and \f$ B(s) \f$ the number of decoded bytes.
 *
 * @par References
 *  - [RFC 4648, section 4](https://www.rfc-editor.org/rfc/rfc4648#section-4) (standard alphabet and padding).
 *  - [RFC 4648, section 5](https://www.rfc-editor.org/rfc/rfc4648#section-5) (URL and filename safe alphabet).
 *  - [RFC 4648, section 3.5](https://www.rfc-editor.org/rfc/rfc4648#section-3.5) (canonical encodings).
 */
#pragma once

#include <TK4CPP/Encode/Error.h>
#include <TK4CPP/Encode/Io.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace TK4CPP::Encode {

/**
 * @brief Base64 codec.
 *
 * The behaviour is controlled by an immutable Options value captured at
 * construction time, so an instance is cheap, thread-safe and reusable.
 *
 * Supported sources/destinations:
 *  - strings and byte arrays: encode() / decode() / decodeToString();
 *  - incremental processing: Encoder and Decoder (feed data in arbitrary chunks);
 *  - streams, files and whole folders: inherited from StreamCodec (see Io.h).
 *
 * @code
 * using namespace TK4CPP::Encode;
 * std::string text = Base64::encodeDefault("Hello");    // "SGVsbG8="
 * auto bytes = Base64::decodeDefault(text);             // std::expected<std::vector<std::byte>, Error>
 * Base64 url{Base64::urlSafe()};                        // RFC 4648 section 5, no padding
 * std::string token = url.encode("\xfb\xff");           // "-_8"
 *
 * Base64{}.encodeFile("in.bin", "in.bin.b64");          // std::expected<void, Error>
 * @endcode
 */
class Base64 : public StreamCodec<Base64> {
public:
    /**
     * @brief Alphabet used for symbols 62 and 63.
     *
     * - `Standard`: symbols 62 and 63 are `+` and `/` (RFC 4648 section 4).
     * - `UrlSafe`: symbols 62 and 63 are `-` and `_` (RFC 4648 section 5).
     *
     * The other 62 symbols are `A`-`Z`, `a`-`z`, `0`-`9` in both alphabets.
     */
    enum class Alphabet {
        Standard, ///< RFC 4648 section 4: `+` and `/`.
        UrlSafe   ///< RFC 4648 section 5: `-` and `_`.
    };

    /**
     * @brief Padding policy.
     *
     * When encoding, any value other than `None` emits `=` padding.
     * When decoding:
     *  - `Required`: the input must carry exactly the padding that completes the last group;
     *    missing padding is InvalidPadding (reported at the end of the input).
     *  - `Optional`: padded and unpadded input are both accepted; if padding is present it
     *    must still have the correct count.
     *  - `None`: any `=` character is rejected with InvalidPadding at the first `=`.
     *
     * When encoding, `Required` and `Optional` produce identical output.
     */
    enum class Padding { Required, Optional, None };

    /**
     * @brief Codec configuration.
     *
     * Value type with defaulted equality. Default: standard alphabet, required padding,
     * no line breaks, whitespace rejected on decode, non-zero trailing bits accepted on decode.
     */
    struct Options {
        Alphabet    alphabet{Alphabet::Standard}; ///< Symbol alphabet.
        Padding     padding{Padding::Required};   ///< Padding policy (see Padding).
        std::size_t lineLength{0};                ///< Encode only: insert CRLF every N output characters (0 = never; 76 = MIME).
                                                  ///< A CRLF is placed between two characters, never before the first or after the last.
        bool        ignoreWhitespace{false};      ///< Decode only: silently skip space, TAB, CR and LF.
                                                  ///< Skipped characters still advance the offset used in error positions.
        bool        strictTrailingBits{false};    ///< Decode only: reject non-zero unused trailing bits (canonical encodings only).

        /**
         * @brief Member-wise equality of all options; the two operands are compared as parameters of the defaulted operator.
         * @return `true` if every member is equal.
         */
        [[nodiscard]] friend constexpr bool operator==(const Options&, const Options&) noexcept = default;
    };

    /**
     * @brief Incremental encoder.
     *
     * Data can be supplied in chunks of any size; the result is identical to
     * encoding the concatenation in one call. After finish() the object is
     * reset and can be reused for a new message.
     *
     * State: up to two pending input bytes (`m_pending`, `m_pendingSize`) and the
     * current output column (`m_column`, used only when line breaks are enabled).
     *
     * @par Algorithm (update)
     * -# If there are pending bytes, move bytes from the chunk into the pending buffer until it holds three.
     *    If it still holds fewer than three, return (the chunk is exhausted).
     * -# Emit one four-symbol group for the completed triple.
     * -# For every full group of three bytes in the chunk, emit four symbols.
     * -# Keep the remaining 0 to 2 bytes as pending input.
     *
     * @par Algorithm (finish)
     * -# If one byte is pending: \f$ v = b_0 \cdot 2^{16} \f$; emit symbols 0 and 1, then `==` if padding is enabled.
     * -# If two bytes are pending: \f$ v = b_0 \cdot 2^{16} + b_1 \cdot 2^{8} \f$; emit symbols 0, 1, 2,
     *    then `=` if padding is enabled.
     * -# Clear the pending bytes and the column counter.
     *
     * Each emitted symbol is \f$ c_k = \left\lfloor v / 2^{s_k} \right\rfloor \bmod 64 \f$ with
     * \f$ (s_0, s_1, s_2, s_3) = (18, 12, 6, 0) \f$, looked up in the alphabet.
     *
     * @par Complexity
     * O(n) time for n input bytes; O(1) extra memory apart from the output.
     *
     * @note Encoding cannot fail; there is no error path.
     */
    class Encoder {
    public:
        /**
         * @brief Creates an encoder with the given options.
         * @param options Alphabet, padding and line-length settings; only the encode-relevant fields are used.
         */
        explicit Encoder(Options options) noexcept;

        /**
         * @brief Encodes a chunk.
         *
         * @param data Bytes to encode; may be empty.
         * @param out  Receives (appends) the characters that are complete so far.
         * @note Output is only produced for complete groups; up to two bytes remain pending until
         *       the next update() or finish().
         */
        void update(std::span<const std::byte> data, std::string& out);

        /**
         * @brief Flushes the last 1-2 buffered bytes, adding padding if required.
         *
         * Afterwards the encoder is reset and may encode a new message.
         * @param out Receives (appends) the final characters.
         * @post No input bytes are pending; the column counter is 0.
         */
        void finish(std::string& out);

    private:
        /**
         * @brief Appends one output character, inserting CRLF first when the line is full.
         *
         * A CRLF is written when `lineLength` is non-zero and the current column equals it.
         * @param c   Character to append.
         * @param out Destination buffer.
         */
        void put(char c, std::string& out);

        /**
         * @brief Encodes three bytes as four symbols.
         *
         * Implements \f$ v = b_0 2^{16} + b_1 2^8 + b_2 \f$ and the four indices of the
         * formula given in the class description.
         * @param b0 First byte (most significant).
         * @param b1 Second byte.
         * @param b2 Third byte (least significant).
         * @param out Destination buffer.
         */
        void emitGroup(std::byte b0, std::byte b1, std::byte b2, std::string& out);

        /// Options captured at construction.
        Options                  m_options;
        /// The 64 symbols of the selected alphabet (static storage).
        std::string_view         m_alphabet;
        /// Input bytes waiting to form a group.
        std::array<std::byte, 3> m_pending{};
        /// Number of valid bytes in m_pending (0 to 2 between calls).
        std::size_t              m_pendingSize{0};
        /// Characters written on the current line.
        std::size_t              m_column{0};
    };

    /**
     * @brief Incremental decoder.
     *
     * Text can be supplied in chunks of any size (even one character at a time).
     * Error offsets are always relative to the first character ever given to the
     * decoder since construction or the last finish(). After an error the decoder
     * keeps returning that error until finish() resets it.
     *
     * State: an accumulator of unused bits (`m_accumulator`, at most 7 bits between
     * symbols), the bit count (`m_bits`), the number of significant symbols
     * (`m_symbolCount`), the number and position of `=` characters (`m_padCount`,
     * `m_firstPad`), the position of the last significant symbol (`m_lastSymbol`),
     * the stream offset (`m_offset`) and the latched error (`m_failed`).
     *
     * @par Decode pipeline
     * @dot
     * digraph Base64Decode {
     *   rankdir=TB;
     *   node [shape=box, fontsize=10];
     *   in     [label="Next input character c at position p"];
     *   ws     [label="ignoreWhitespace and c is SP, TAB, CR or LF?", shape=diamond];
     *   pad    [label="c is '=' ?", shape=diamond];
     *   afterp [label="padCount > 0 ?", shape=diamond];
     *   tbl    [label="value = table[c]; value < 0 ?", shape=diamond];
     *   acc    [label="acc = (acc << 6) | value; bits += 6; symbols += 1"];
     *   emit   [label="bits >= 8 ?", shape=diamond];
     *   out    [label="bits -= 8; emit byte (acc >> bits) & 0xFF; acc &= 2^bits - 1"];
     *   next   [label="Next character"];
     *   eInvPad [label="error InvalidPadding at p", shape=box, style=filled, fillcolor=mistyrose];
     *   eInvCh  [label="error InvalidCharacter at p", shape=box, style=filled, fillcolor=mistyrose];
     *   fin    [label="finish(): checkEnd()"];
     *   in -> ws;
     *   ws -> next [label="yes: skip"];
     *   ws -> pad  [label="no"];
     *   pad -> next [label="yes: remember first '=', count it"];
     *   pad -> afterp [label="no"];
     *   afterp -> eInvPad [label="yes"];
     *   afterp -> tbl [label="no"];
     *   tbl -> eInvCh [label="yes"];
     *   tbl -> acc [label="no"];
     *   acc -> emit;
     *   emit -> out [label="yes"];
     *   emit -> next [label="no"];
     *   out -> next;
     *   next -> in [label="more input"];
     *   next -> fin [label="end of input"];
     * }
     * @enddot
     *
     * @par Algorithm (update, per character)
     * -# If an error was latched, return it.
     * -# If whitespace skipping is on and the character is SP, TAB, CR or LF, skip it.
     * -# If the character is `=`, count it and remember the position of the first one.
     * -# If any `=` was already seen, fail with InvalidPadding at this position.
     * -# Look the character up; a value below 0 fails with InvalidCharacter at this position.
     * -# Append six bits: \f$ a \leftarrow 64a + x \f$ and \f$ m \leftarrow m + 6 \f$.
     * -# While \f$ m \ge 8 \f$: \f$ m \leftarrow m - 8 \f$, emit byte \f$ \lfloor a / 2^{m} \rfloor \bmod 256 \f$,
     *    then \f$ a \leftarrow a \bmod 2^{m} \f$.
     *
     * @par Algorithm (finish, checkEnd)
     * -# Return the latched error, if any.
     * -# Let \f$ r = s \bmod 4 \f$ with \f$ s \f$ the number of significant symbols.
     *    If \f$ r = 1 \f$ fail with InvalidLength at the end offset (six bits cannot form a byte).
     * -# Let \f$ p = (4 - r) \bmod 4 \f$ be the required padding count.
     *    If `=` was seen: fail with InvalidPadding at the first `=` unless padding is not `None`
     *    and the count equals \f$ p \f$.
     *    If no `=` was seen and \f$ p > 0 \f$ and padding is `Required`: fail with InvalidPadding at the end offset.
     * -# If `strictTrailingBits` is set and the unused bits are non-zero: fail with NonZeroTrailingBits
     *    at the last significant symbol.
     * -# Reset the decoder in every case.
     *
     * @par Complexity
     * O(n) time for n input characters; O(1) state. The 256-entry reverse table is shared
     * (static storage) and is not copied per decoder.
     *
     * @warning When `strictTrailingBits` is off, non-zero unused bits are accepted and silently discarded,
     *          so different encoded texts can decode to the same bytes.
     */
    class Decoder {
    public:
        /**
         * @brief Creates a decoder with the given options.
         * @param options Alphabet, padding, whitespace and strictness settings.
         */
        explicit Decoder(Options options) noexcept;

        /**
         * @brief Decodes a chunk.
         *
         * Bytes are appended to `out` as soon as they are complete. On error the bytes
         * already produced by this call remain in `out`.
         *
         * @param text Encoded characters; may be empty.
         * @param out  Receives (appends) the bytes decoded so far (raw binary, not necessarily text).
         * @return Success or the first error found. Once an error is latched, every later
         *         update() returns the same error without reading the text.
         * @note Only finish() clears a latched error.
         */
        [[nodiscard]] std::expected<void, Error> update(std::string_view text, std::string& out);

        /**
         * @brief Signals the end of the input and performs the final checks (length, padding, trailing bits).
         *
         * @param out Unused by Base64 (no bytes are produced at the end); kept for the common codec interface.
         * @return Success or the final-validation Error. The decoder is reset in both cases.
         * @post The decoder is reset: counters, accumulator, offset and any latched error are cleared.
         */
        [[nodiscard]] std::expected<void, Error> finish(std::string& out);

    private:
        /**
         * @brief Latches an error and wraps it for the caller.
         *
         * @param error The error to report.
         * @return The error in `std::unexpected`.
         */
        [[nodiscard]] std::unexpected<Error> fail(Error error);

        /**
         * @brief Performs the end-of-input checks of the algorithm described in the class.
         *
         * @return Success, or the error found by the final checks (or the latched error).
         */
        [[nodiscard]] std::expected<void, Error> checkEnd() const;

        /** @brief Clears all counters, the accumulator and the latched error. */
        void reset() noexcept;

        /// Options captured at construction.
        Options              m_options;
        /// Reverse lookup table for the selected alphabet (-1 = invalid).
        const std::int8_t*   m_table;
        /// Unused bits not yet emitted; always below \f$ 2^{m\_bits} \f$.
        std::uint32_t        m_accumulator{0};
        /// Number of unused bits in m_accumulator (0 to 7 between symbols).
        unsigned             m_bits{0};
        /// Significant symbols seen so far.
        std::size_t          m_symbolCount{0};
        /// Number of `=` characters seen.
        std::size_t          m_padCount{0};
        /// Position of the first `=` (valid when m_padCount != 0).
        std::size_t          m_firstPad{0};
        /// Position of the last significant symbol.
        std::size_t          m_lastSymbol{0};
        /// Characters consumed by completed update() calls.
        std::size_t          m_offset{0};
        /// Latched error; set by the first failure.
        std::optional<Error> m_failed;
    };

    /** @brief Creates a codec with the default options (standard alphabet, required padding). */
    Base64() noexcept = default;

    /**
     * @brief Creates a codec with the given options.
     * @param options Settings used by every operation of this codec.
     */
    explicit Base64(Options options) noexcept : m_options(options) {}

    /**
     * @brief Options for the URL and filename safe variant without padding (as used by JWT).
     *
     * Equivalent to `Options{.alphabet = UrlSafe, .padding = None}`.
     * @return The options value.
     */
    [[nodiscard]] static constexpr Options urlSafe() noexcept {
        return Options{.alphabet = Alphabet::UrlSafe, .padding = Padding::None};
    }

    /**
     * @brief Options for MIME (RFC 2045): standard alphabet, 76 columns, whitespace tolerated on decode.
     *
     * Equivalent to `Options{.lineLength = 76, .ignoreWhitespace = true}`. Padding stays `Required`.
     * @return The options value.
     */
    [[nodiscard]] static constexpr Options mime() noexcept {
        return Options{.lineLength = 76, .ignoreWhitespace = true};
    }

    /**
     * @brief Returns the options of this codec.
     * @return A reference to the stored options; valid for the lifetime of the codec.
     */
    [[nodiscard]] const Options& options() const noexcept { return m_options; }

    /**
     * @brief Creates an incremental encoder configured like this codec.
     * @return A new, empty Encoder.
     */
    [[nodiscard]] Encoder makeEncoder() const noexcept { return Encoder{m_options}; }

    /**
     * @brief Creates an incremental decoder configured like this codec.
     * @return A new, empty Decoder.
     */
    [[nodiscard]] Decoder makeDecoder() const noexcept { return Decoder{m_options}; }

    /**
     * @brief Suffix used by encodeFolder()/decodeFolder() when none is given: `.b64`.
     * @return The suffix, with static storage duration.
     */
    [[nodiscard]] static constexpr std::string_view defaultFileSuffix() noexcept { return ".b64"; }

    /**
     * @brief Computes the exact length of the encoded output.
     *
     * With padding (\f$ p \neq \text{None} \f$): \f$ L_0 = 4 \lceil n/3 \rceil \f$.
     * Without padding: \f$ L_0 = \lfloor (4n+2)/3 \rfloor \f$.
     * With line breaks (\f$ N \f$ = lineLength \f$ > 0 \f$ and \f$ L_0 > 0 \f$):
     * \f[ L = L_0 + 2 \left\lfloor \frac{L_0 - 1}{N} \right\rfloor \f]
     * i.e. one CRLF between consecutive full lines and none at either end.
     *
     * @param inputSize Number of input bytes.
     * @return Number of characters produced by encode(), line breaks included.
     * @note Exact for every input size; no allocation.
     */
    [[nodiscard]] std::size_t encodedSize(std::size_t inputSize) const noexcept;

    /**
     * @brief Upper bound for the number of bytes produced by decoding.
     *
     * \f[ \text{maxDecodedSize}(m) = 3 \left\lfloor \frac{m}{4} \right\rfloor + 3 \f]
     * for \f$ m \f$ input characters.
     * @param encodedSize Number of input characters.
     * @return A value that is never smaller than the real decoded size.
     * @note Used to reserve the output buffer in decodeToString().
     */
    [[nodiscard]] static constexpr std::size_t maxDecodedSize(std::size_t encodedSize) noexcept {
        return (encodedSize / 4) * 3 + 3;
    }

    /**
     * @brief Encodes a byte sequence.
     *
     * Reserves encodedSize() characters and runs one Encoder over the whole input.
     * @param data Bytes to encode; may be empty (the result is then empty).
     * @return The Base64 text.
     * @note Cannot fail.
     */
    [[nodiscard]] std::string encode(std::span<const std::byte> data) const;

    /**
     * @brief Encodes the bytes of a string (no charset conversion is performed).
     *
     * @param text Input text; every byte, including NUL, is encoded.
     * @return The Base64 text.
     */
    [[nodiscard]] std::string encode(std::string_view text) const;

    /**
     * @brief Encodes any contiguous range of bytes (`std::vector<std::uint8_t>`, `std::array<char, N>`, ...).
     *
     * Forwards to encode(std::span<const std::byte>) const through asBytes().
     * @tparam R A ByteRange type.
     * @param range The data to encode.
     * @return The Base64 text.
     * @see ByteRange
     */
    template <ByteRange R>
    [[nodiscard]] std::string encode(const R& range) const {
        return encode(asBytes(range));
    }

    /**
     * @brief Decodes Base64 text into bytes.
     *
     * @param text Encoded text.
     * @return The decoded bytes, or an Error describing the first problem found
     *         (see Decoder for the positions reported).
     * @note Accepts the same input as Decoder with the codec's options; the empty text decodes to an empty vector.
     */
    [[nodiscard]] std::expected<std::vector<std::byte>, Error> decode(std::string_view text) const;

    /**
     * @brief Decodes Base64 text into a std::string holding the raw bytes.
     *
     * Runs one Decoder over the whole text, reserving maxDecodedSize() bytes, then finish().
     * @param text Encoded text.
     * @return The decoded bytes as a string, or an Error.
     * @note The result is not guaranteed to be valid text in any charset.
     */
    [[nodiscard]] std::expected<std::string, Error> decodeToString(std::string_view text) const;

    /**
     * @brief Encodes with the default options.
     * @see encode(std::span<const std::byte>) const
     * @param data Bytes to encode.
     * @return The standard, padded, unwrapped Base64 text.
     */
    [[nodiscard]] static std::string encodeDefault(std::span<const std::byte> data);
    /**
     * @brief Encodes with the default options.
     * @see encode(std::string_view) const
     * @param text Text whose bytes are encoded.
     * @return The standard, padded, unwrapped Base64 text.
     */
    [[nodiscard]] static std::string encodeDefault(std::string_view text);
    /**
     * @brief Encodes with the default options.
     * @see encode(const R&) const
     * @tparam R A ByteRange type.
     * @param range The data to encode.
     * @return The standard, padded, unwrapped Base64 text.
     */
    template <ByteRange R>
    [[nodiscard]] static std::string encodeDefault(const R& range) {
        return encodeDefault(asBytes(range));
    }
    /**
     * @brief Decodes with the default options.
     * @see decode(std::string_view) const
     * @param text Encoded text.
     * @return The decoded bytes, or an Error. Padding is required and whitespace is rejected.
     */
    [[nodiscard]] static std::expected<std::vector<std::byte>, Error> decodeDefault(std::string_view text);

private:
    /// Options of this codec; the default-constructed value is the standard configuration.
    Options m_options{};
};

} // namespace TK4CPP::Encode
