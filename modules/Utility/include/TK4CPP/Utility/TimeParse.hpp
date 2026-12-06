/**
 * @file TimeParse.hpp
 * @brief Parsing of user supplied points in time ("2026-03-15", "7d").
 * @details parseTimestamp() accepts two families of text: a relative age ("7d" = seven days before a reference
 *          instant) and an absolute local date or date-time. The result is always Unix seconds, so it can be
 *          compared with FileStat::modified and with FolderFilter bounds.
 *
 *          @warning Absolute times are interpreted in the process local time zone through std::mktime(). Times
 *          inside a daylight-saving gap (a local time that does not exist) are normalised by the C library, which
 *          is implementation-defined, and this module does not detect it.
 * @since 0.1.0
 */

#pragma once

#include <chrono>
#include <cstdint>
#include <optional>
#include <string_view>

#include "TK4CPP/Utility/Export.h"

namespace TK4CPP::Utility
{
    /**
     * @brief Parse a point in time into Unix seconds.
     * @details Accepted forms:
     *          - a relative age <tt>\<N\>\<unit\></tt> with unit <tt>s, m, h, d, w</tt>, meaning "N units before @p now";
     *          - <tt>YYYY-MM-DD</tt>, <tt>YYYY-MM-DDTHH:MM</tt>, <tt>YYYY-MM-DDTHH:MM:SS</tt> (a space may replace the
     *            <tt>T</tt>), interpreted as local time.
     *          A date without a time is the start of that day, or its last second when @p endOfDay is set (use it for
     *          "before" bounds so that <tt>2026-03-31</tt> includes the whole day). Impossible dates such as
     *          2026-02-31 are rejected instead of being normalised.
     *
     *          The relative form is \f$ t = t_{\text{now}} - n \cdot u \f$, where \f$ n \f$ is the decimal count and
     *          \f$ u \f$ is 1, 60, 3600, 86400 or 604800 seconds for s, m, h, d, w. The count must be at most
     *          100000000, so the subtraction cannot overflow 64 bits.
     *
     *          The absolute form is scanned with the C <tt>sscanf()</tt> conversions, so it is lenient: a single digit
     *          per field is accepted ("2026-3-5"), and whitespace before a numeric field is skipped. The seconds field
     *          accepts 60 (a leap second); std::mktime() then rolls the value into the next minute, so
     *          "2026-03-15T10:30:60" returns the same instant as "2026-03-15T10:31:00".
     * @par Algorithm
     *      1. Return std::nullopt for empty text.
     *      2. If the text is longer than one character, ends in s, m, h, d or w, and everything before the suffix is
     *         decimal digits: parse the count \f$ n \f$ (at most 10^8), return \f$ \text{now} - n \cdot u \f$.
     *      3. Otherwise scan "YYYY-MM-DD" with sscanf(); require exactly three conversions.
     *      4. If characters remain, require a 'T' or a space, then "HH:MM:SS" or "HH:MM"; the time must consume the
     *         rest of the text exactly.
     *      5. Reject any field outside month 1..12, day 1..31, hour 0..23, minute 0..59, second 0..60, year >= 1.
     *      6. With no time given and @p endOfDay set, use 23:59:59.
     *      7. Fill a std::tm with tm_isdst = -1 and call std::mktime(); a result of -1 is rejected.
     *      8. Reject the date if mktime() changed the day or month (for example 2026-02-31 becomes March 3), then
     *         return the instant as int64.
     * @par Complexity
     *      O(L) in the length L of @p text, plus the cost of std::mktime().
     * @par References
     *      [std::mktime](https://en.cppreference.com/w/cpp/chrono/c/mktime) (local time conversion used here).
     * @param text     Text to parse.
     * @param endOfDay See above.
     * @param now      Reference for relative forms.
     * @return Seconds since the Unix epoch, or std::nullopt if the text is not understood. Never throws on malformed
     *         input; std::mktime() may depend on the process time zone state.
     * @warning Not safe to call concurrently with code that changes the TZ environment variable or calls tzset().
     */
    [[nodiscard]] TK4CPP_UTILITY_EXPORT std::optional<std::int64_t> parseTimestamp(
        std::string_view text, bool endOfDay = false,
        std::chrono::system_clock::time_point now = std::chrono::system_clock::now());
} // namespace TK4CPP::Utility
