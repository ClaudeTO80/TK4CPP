/**
 * @file CronExpression.h
 * @brief UTC cron expression parser and next-occurrence calculator.
 */
#pragma once

#include <TK4CPP/Scheduler/Export.h>

#include <TK4CPP/Scheduler/Error.h>
#include <TK4CPP/Scheduler/Types.h>

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace TK4CPP::Scheduler {

/**
 * @brief Parsed cron expression, evaluated in UTC.
 *
 * @details Syntax: `[sec] min hour day-of-month month day-of-week`, five or six whitespace-separated
 * fields. Each field accepts `*`, a value, a range `a-b`, a list `a,b,c` and steps `*&#47;n`, `a-b/n`, `a/n`.
 * Month and weekday names (JAN..DEC, SUN..SAT, case-insensitive) are accepted; weekday 0 and 7 are both Sunday.
 *
 * Value domains of the fields:
 * \f[ \text{sec}, \text{min} \in [0, 59], \quad \text{hour} \in [0, 23], \quad \text{dom} \in [1, 31], \quad \text{month} \in [1, 12], \quad \text{dow} \in [0, 7] \f]
 *
 * A step over a range `a-b/n` selects the values
 * \f[ \{\, a + j\,n \;:\; j \in \mathbb{N},\ a + j\,n \le b \,\}, \f]
 * `a/n` is the same with b = maximum of the field, and `*&#47;n` starts at the minimum of the field.
 *
 * When the day-of-month and day-of-week fields are both restricted (neither starts with `*`), a day matches
 * if *either* matches (Vixie cron). Otherwise both must match.
 *
 * Not supported (Quartz-only): `?`, `L`, `W`, `#`, year field. There is no time-zone or DST handling: all
 * instants are UTC.
 *
 * @par References
 * - [crontab(5)](https://man7.org/linux/man-pages/man5/crontab.5.html): the classic syntax this dialect follows.
 * @sa CronExpression::parse, CronExpression::next, CronExpression::matches
 */
class TK4CPP_SCHEDULER_EXPORT CronExpression {
public:
    /**
     * @brief Parses an expression; returns ErrorCode::InvalidCron on failure.
     * @param expression Cron text: 5 or 6 whitespace-separated fields. Leading, trailing and repeated spaces are allowed.
     * @return The parsed expression (text() returns the input unchanged), or InvalidCron with a message that names the failing field.
     * @post On success every field mask is set and the star flags are recorded.
     * @par Algorithm
     * -# Split the text at ASCII whitespace into fields. Require 5 or 6 fields, otherwise InvalidCron.
     * -# If there are 6 fields, the first is the seconds field (domain 0 to 59). With 5 fields the seconds mask is bit 0 only (second 0).
     * -# Parse minutes (0 to 59), hours (0 to 23) and day-of-month (1 to 31) with parseField.
     * -# Parse months (1 to 12; JAN..DEC map to 1..12) and day-of-week (0 to 7; SUN..SAT map to 0..6).
     * -# If bit 7 of the day-of-week mask is set, move it to bit 0 (Sunday) and clear bit 7.
     * -# Record domStar and dowStar as "the field starts with '*'" and store the input text.
     * @par Complexity
     * O(L) for an expression of length L: each field is scanned once and the masks have fixed size.
     */
    [[nodiscard]] static Result<CronExpression> parse(std::string_view expression);

    /**
     * @brief First matching second strictly after @p after.
     * @param after Reference instant. Its sub-second part is ignored: the search starts at the first whole second after floor(after).
     * @return The instant, or empty if no match exists within the search horizon (about nine years; for example `0 0 31 2 *`).
     * @par Algorithm
     * -# Set t := floor_s(after) + 1 s and horizon := t + H.
     * -# While t <= horizon:
     *    1. If the month of t is not in months, set t := 00:00:00 on the first day of the next month; repeat.
     *    2. If the date of t does not match (dayMatches), set t := the next midnight; repeat.
     *    3. If the hour of t is not in hours, set t := hour + 1 of the same day (the next midnight after hour 23); repeat.
     *    4. If the minute of t is not in minutes, set t := the next minute boundary; repeat.
     *    5. If the second of t is not in seconds, set t := t + 1 s; repeat.
     *    6. Return t.
     * -# Return empty.
     * @par Formulas
     * The search horizon is
     * \f[ H = 366 \cdot 9 \ \text{days} \approx 9 \text{ years}, \f]
     * long enough to reach a 29 February across the skipped leap century 2100 (2096 to 2104).
     * @par Complexity
     * Every iteration moves t past a month, a day, an hour, a minute or a second, so the work is bounded by the
     * number of days in H (3 294) times the jumps made on each day. Unsatisfiable expressions are rejected after
     * scanning the days of the horizon; satisfiable ones normally finish within a few iterations.
     * @sa matches, nextFireAfter
     */
    [[nodiscard]] std::optional<TimePoint> next(TimePoint after) const;

    /**
     * @brief True if the second containing @p tp matches the expression.
     * @param tp Instant; its sub-second part is ignored (floor to whole seconds).
     * @return true when the second, minute, hour and month masks contain the corresponding value and dayMatches holds.
     * @par Complexity
     * O(1).
     */
    [[nodiscard]] bool matches(TimePoint tp) const;

    /// @brief The original expression text.
    [[nodiscard]] const std::string& text() const noexcept { return text_; }

private:
    /// @brief Default constructor; objects are created only by parse().
    CronExpression() = default;

    /**
     * @brief Day-level match of the day-of-month and day-of-week masks.
     * @param ymd Calendar date (UTC) whose day of month is tested against daysOfMonth_.
     * @param day The same date as a day count, whose weekday is tested against daysOfWeek_.
     * @return true when the date matches. If either field is unrestricted both must match; if both are restricted, either may match.
     * @par Formulas
     * \f[ \text{match} = \begin{cases} \text{dom} \land \text{dow} & \text{if } \mathit{domStar} \lor \mathit{dowStar}, \\ \text{dom} \lor \text{dow} & \text{otherwise.} \end{cases} \f]
     * @par Complexity
     * O(1).
     */
    [[nodiscard]] bool dayMatches(std::chrono::year_month_day ymd, std::chrono::sys_days day) const;

    /// Expression text exactly as given to parse(), including any extra whitespace.
    std::string text_;
    /// Allowed seconds: bit s is set when second s (0 to 59) matches.
    std::uint64_t seconds_{0};
    /// Allowed minutes: bit m is set when minute m (0 to 59) matches.
    std::uint64_t minutes_{0};
    /// Allowed hours: bit h is set when hour h (0 to 23) matches.
    std::uint32_t hours_{0};
    /// Allowed days of month: bit d is set when day d (1 to 31) matches.
    std::uint32_t daysOfMonth_{0};
    /// Allowed months: bit m is set when month m (1 to 12) matches.
    std::uint16_t months_{0};
    /// Allowed weekdays: bit w is set when weekday w (0 = Sunday, 6 = Saturday) matches. Bit 7 is folded into bit 0 at parse time.
    std::uint8_t daysOfWeek_{0};
    /// True when the day-of-month field starts with `*`, meaning unrestricted.
    bool domStar_{true};
    /// True when the day-of-week field starts with `*`, meaning unrestricted.
    bool dowStar_{true};
};

} // namespace TK4CPP::Scheduler
