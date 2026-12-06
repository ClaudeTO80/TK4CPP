/**
 * @file SizeFormat.hpp
 * @brief Human readable byte counts: formatting and parsing.
 * @details Two complementary operations. formatSize() turns a byte count into text in one of three unit
 *          systems (SizeUnits). parseSize() turns user text such as "1.5MB" or "2GiB" back into a byte count.
 *          Both functions are locale independent: the decimal separator is always a dot, and neither function
 *          reads or changes global state.
 *
 *          @warning The two directions do not round-trip for the default unit system. formatSize() with
 *          SizeUnits::Binary prints 2^20 bytes as "1.00 MB", but parseSize() reads "MB" as 10^6 bytes.
 *          Use SizeUnits::Iec for text that must be parsed back exactly, or parseSize() with the "MiB" spelling.
 * @since 0.1.0
 */

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "TK4CPP/Utility/Export.h"

namespace TK4CPP::Utility
{
    /**
     * @brief Unit system used by formatSize().
     * @details The three systems differ only in the base of the scale and in the label of each step:
     *          - Binary and Iec scale by 1024 per step (\f$ 2^{10} \f$);
     *          - Decimal scales by 1000 per step (\f$ 10^{3} \f$).
     *          The step labels are B, then KB/kB/KiB for the first unit, and so on up to PB/PiB.
     * @see formatSize()
     */
    enum class SizeUnits
    {
        Binary,  ///< Powers of 1024 with the labels B, KB, MB, GB, TB, PB (the historical FolderHandler::formatSize output).
        Decimal, ///< Powers of 1000 with the SI labels B, kB, MB, GB, TB, PB (what file managers and disk vendors show).
        Iec      ///< Powers of 1024 with the unambiguous labels B, KiB, MiB, GiB, TiB, PiB.
    };

    /**
     * @brief Format a byte count, e.g. "1.50 MB".
     * @details The value is scaled by the base \f$ B \f$ of the unit system (1000 or 1024) until it is below
     *          \f$ B \f$ or the largest label (PB) is reached:
     *          \f[
     *            k = \min\bigl(5,\ \lfloor \log_{B} b \rfloor\bigr), \qquad v = \frac{b}{B^{k}}, \qquad k = 0 \text{ for } b < B,
     *          \f]
     *          where \f$ b \f$ is the byte count and \f$ v \f$ the printed value. Plain byte counts (\f$ k = 0 \f$) are
     *          printed as an integer, e.g. "1023 B" and "0 B".
     * @par Algorithm
     *      1. Select the base \f$ B \f$ (1000 for SizeUnits::Decimal, 1024 otherwise) and the label table.
     *      2. Convert the byte count to double and set \f$ k = 0 \f$.
     *      3. While \f$ v \ge B \f$ and \f$ k < 5 \f$: divide \f$ v \f$ by \f$ B \f$ and increment \f$ k \f$.
     *      4. If \f$ k = 0 \f$ print the integer byte count followed by " B".
     *      5. Otherwise print \f$ v \f$ with @p precision digits after the point (clamped to 0..6), a space, and the
     *         label of step \f$ k \f$.
     *      6. Replace any comma produced by the C library with a dot.
     * @par Complexity
     *      O(1): at most five divisions and one snprintf() call.
     * @note The byte count is converted to double before scaling, so counts above \f$ 2^{53} \f$ lose their low
     *       digits in the printed value. The unit never changes because of this.
     * @note The scale stops at PB. A count above 1 PB is printed as a large number of PB, for example
     *       \f$ 2^{70} \f$ bytes prints as "1048576.00 PB" with the default precision.
     * @param bytes     Value to format.
     * @param units     Unit system; see SizeUnits.
     * @param precision Digits after the decimal point for values of one kilo-unit or more (0..6);
     *                  plain bytes are always printed as an integer. Values outside 0..6 are clamped.
     * @return The formatted text (decimal point, never a locale-dependent separator). Never throws
     *         except std::bad_alloc from the string allocation.
     * @see parseSize()
     * @see TK4CPP::Utility::FolderHandler::formatSize()
     */
    [[nodiscard]] TK4CPP_UTILITY_EXPORT std::string formatSize(std::uintmax_t bytes,
                                                              SizeUnits units = SizeUnits::Binary,
                                                              int precision = 2);

    /**
     * @brief Parse a size such as "500", "10k", "1.5MB", "2GiB".
     * @details No suffix or "B" means bytes. <tt>k/kB, M/MB, G/GB, T/TB</tt> are powers of 1000 (the units file
     *          managers show); <tt>KiB, MiB, GiB, TiB</tt> are powers of 1024. Letters are case-insensitive.
     *          Decimals are rounded to the nearest byte, with halves rounded away from zero.
     *
     *          Accepted number syntax: a run of ASCII digits and dots with at most one dot, such as "5", "1.5",
     *          ".5" or "10." (the last two are accepted by the number parser). Exponents ("1e3"), signs, and
     *          spaces are rejected.
     *
     *          Accepted suffixes (case-insensitive): "", "b", "k", "kb", "m", "mb", "g", "gb", "t", "tb",
     *          "kib", "mib", "gib", "tib".
     * @par Algorithm
     *      1. Take the longest prefix made of digits and dots as the number. Return std::nullopt if it is empty.
     *      2. Return std::nullopt if the number contains more than one dot.
     *      3. Lower-case the remaining ASCII letters to form the suffix.
     *      4. Map the suffix to a multiplier \f$ m \f$ (table in the details above); an unknown suffix returns std::nullopt.
     *      5. Convert the number with std::from_chars to double; require that the whole number is consumed.
     *      6. Compute \f$ n = \operatorname{round}(x \cdot m) \f$ and return std::nullopt if \f$ n < 0 \f$, \f$ n \ge 2^{64} \f$,
     *         or the value is NaN.
     * @par Complexity
     *      O(L) in the length L of @p text.
     * @note The decimal and binary spellings differ by design: parseSize("1MB") is 1000000 but
     *       formatSize(1000000, SizeUnits::Binary) is "976.56 KB". Choose the spelling deliberately.
     * @param text Text to parse; surrounding spaces are not accepted.
     * @return The byte count, or std::nullopt if @p text is malformed, negative or does not fit in 64 bits.
     *         Never throws on malformed input.
     * @see formatSize()
     */
    [[nodiscard]] TK4CPP_UTILITY_EXPORT std::optional<std::uintmax_t> parseSize(std::string_view text);
} // namespace TK4CPP::Utility
