/**
 * @file Glob.hpp
 * @brief Shell-style wildcard matching for file names (header-only).
 * @details Supported syntax: <tt>*</tt> (any sequence, possibly empty), <tt>?</tt> (exactly one UTF-8 code
 *          point), <tt>[abc]</tt>, <tt>[a-z]</tt> and the negations <tt>[!abc]</tt> / <tt>[^abc]</tt> (class
 *          members are single bytes, so ranges are meaningful for ASCII), and a backslash to escape the next
 *          character. A <tt>[</tt> without a closing <tt>]</tt> is matched literally. Matching is case sensitive
 *          unless requested; case folding is ASCII only. The algorithm is iterative with a single backtrack
 *          point (O(pattern * text) worst case, never exponential), so hostile patterns cannot stall a search.
 *          Path separators get no special treatment: match against a bare file name.
 *
 *          The module is pure header code with no state, so every function is thread-safe and noexcept.
 * @par Syntax summary
 *      | Pattern    | Matches                                                                 |
 *      |------------|-------------------------------------------------------------------------|
 *      | `*`        | any sequence of characters, including none                              |
 *      | `?`        | exactly one UTF-8 code point (one byte if the input is ill-formed)      |
 *      | `[abc]`    | one byte equal to a, b or c                                             |
 *      | `[a-z]`    | one byte in the inclusive byte range a..z                               |
 *      | `[!x]`, `[^x]` | one byte that is not x                                              |
 *      | `\c`       | the literal character c (a trailing lone backslash matches a backslash) |
 *
 *      Inside a bracket expression a backslash is an ordinary character. A `]` directly after `[` or `[!` is a
 *      member of the class, not its end.
 * @since 0.1.0
 */

#pragma once

#include <cstddef>
#include <string_view>

#include "TK4CPP/Utility/Utf8.hpp"

namespace TK4CPP::Utility
{
    namespace detail
    {
        /**
         * @brief Length of the character at @p s[i]: a whole UTF-8 sequence, or 1 byte when ill-formed.
         * @param s Text to inspect.
         * @param i Index of the character; must be less than <tt>s.size()</tt>.
         * @return 1..4 for a well-formed sequence, otherwise 1 (never 0, so a caller always makes progress).
         */
        inline std::size_t glyphLength(std::string_view s, std::size_t i) noexcept
        {
            std::size_t const n = utf8SequenceLength(s, i);
            return n == 0 ? 1 : n;
        }

        /**
         * @brief Match one pattern element at @p p against the character at @p t.
         * @details An element is one of: a `?` (matches one character), a bracket expression `[...]`, an escaped
         *          character `\c`, or one literal character. The pattern position always advances past the element,
         *          even when it fails, so the caller can decide whether to backtrack.
         * @par Algorithm
         *      1. If the element is `?`: advance the pattern by one, advance the text by one character, return true.
         *      2. If the element starts with `[`: look for the closing `]`. The class starts after an optional `!`
         *         or `^`; a `]` in the first position of the class is a member. Without a closing `]` the `[`
         *         is treated as a literal character and step 4 applies.
         *      3. For a class: scan its members. A member `x-y` with at least one character after `-` is a byte range,
         *         where `x` and `y` are folded when case is ignored. Set `in` if the text byte is a member.
         *         Advance the pattern past the `]`. Return false if `in == negate`; otherwise advance the text by one
         *         byte and return true.
         *      4. Otherwise: if the element is a backslash followed by a character, the escaped character is the
         *         literal. Advance the pattern past it, compare with the folded text byte, and advance the text on a match.
         * @par Complexity
         *      O(k) in the length k of the bracket expression (O(1) for other elements).
         * @param pattern       Whole wildcard pattern.
         * @param text          Whole candidate text; @p t is always a valid position inside it.
         * @param caseSensitive False folds ASCII letters on both sides.
         * @param[in,out] p     Pattern position; advanced past the element on return (also when it fails).
         * @param[in,out] t     Text position; advanced past the consumed character on a match.
         * @return True if the element matched.
         */
        inline bool globElement(std::string_view pattern, std::size_t& p, std::string_view text, std::size_t& t,
                                bool caseSensitive) noexcept
        {
            auto const fold = [&](char c) { return caseSensitive ? c : asciiLower(c); };
            char const pc = pattern[p];
            if (pc == '?') {
                ++p;
                t += glyphLength(text, t);
                return true;
            }
            if (pc == '[') {
                // A ']' directly after '[' or '[!' belongs to the class.
                std::size_t q = p + 1;
                bool negate = false;
                if (q < pattern.size() && (pattern[q] == '!' || pattern[q] == '^')) { negate = true; ++q; }
                std::size_t const first = q;
                while (q < pattern.size() && (pattern[q] != ']' || q == first)) ++q;
                if (q < pattern.size()) {
                    char const c = fold(text[t]);
                    bool in = false;
                    for (std::size_t k = first; k < q; ++k) {
                        if (k + 2 < q && pattern[k + 1] == '-') {
                            if (c >= fold(pattern[k]) && c <= fold(pattern[k + 2])) in = true;
                            k += 2;
                        } else if (c == fold(pattern[k])) {
                            in = true;
                        }
                    }
                    p = q + 1;
                    if (in == negate) return false;
                    ++t;
                    return true;
                }
                // No closing bracket: literal '['.
            }
            std::size_t at = p;
            if (pc == '\\' && p + 1 < pattern.size()) at = p + 1;
            p = at + 1;
            if (fold(pattern[at]) != fold(text[t])) return false;
            ++t;
            return true;
        }
    } // namespace detail

    /**
     * @brief Test whether @p text matches the wildcard @p pattern as a whole.
     * @details The match is anchored at both ends: the pattern must consume the whole text. This is the usual
     *          shell rule for file names, so "*.log" matches "app.log" but not "app.log.1".
     * @par Algorithm
     *      1. Keep a pattern position \f$ p \f$, a text position \f$ t \f$, and the position of the most recent `*`
     *         (\f$ p_*, t_* \f$), initially unset.
     *      2. While \f$ t \f$ has characters left:
     *         a. If the pattern at \f$ p \f$ is `*`, record \f$ p_* = p+1 \f$, \f$ t_* = t \f$, advance \f$ p \f$ past
     *            the star, and continue.
     *         b. Otherwise, if \f$ p \f$ has an element, try to match it at \f$ t \f$ with detail::globElement().
     *            On success advance both positions and continue.
     *         c. Otherwise, if no star was recorded, return false.
     *         d. Otherwise, let the last star absorb one more character: \f$ t_* \f$ advances by one character, and
     *            \f$ p = p_* \f$, \f$ t = t_* \f$. This is the single backtrack point.
     *      3. When the text is exhausted, skip any remaining `*` in the pattern.
     *      4. Return true if the pattern is exhausted, otherwise false.
     * @par Complexity
     *      O(n * m) in the worst case for a pattern of length n and text of length m, using O(1) extra memory.
     *      Each star backtracks at most once per text character.
     * @par Example
     *      @code
     *      globMatch("img[0-9].png", "img7.png");   // true
     *      globMatch("*.LOG", "app.log", false);    // true (ASCII folding)
     *      globMatch("[!.]*", ".hidden");           // false
     *      @endcode
     * @param pattern       Wildcard expression (see the file documentation); an empty pattern matches only "".
     * @param text          Candidate string, normally a file name.
     * @param caseSensitive False folds ASCII letters on both sides.
     * @return True on a full match.
     */
    [[nodiscard]] inline bool globMatch(std::string_view pattern, std::string_view text,
                                        bool caseSensitive = true) noexcept
    {
        std::size_t p = 0, t = 0;
        std::size_t starP = std::string_view::npos, starT = 0;
        while (t < text.size()) {
            if (p < pattern.size() && pattern[p] == '*') {
                starP = ++p;
                starT = t;
                continue;
            }
            if (p < pattern.size()) {
                std::size_t np = p, nt = t;
                if (detail::globElement(pattern, np, text, nt, caseSensitive)) {
                    p = np;
                    t = nt;
                    continue;
                }
            }
            if (starP == std::string_view::npos) return false;
            // Retry with the star swallowing one more character.
            starT += detail::glyphLength(text, starT);
            p = starP;
            t = starT;
        }
        while (p < pattern.size() && pattern[p] == '*') ++p;
        return p == pattern.size();
    }

    /**
     * @brief Case-aware substring test.
     * @details Used by FolderHandler's filter for FolderFilter::nameContains. The case-sensitive branch delegates
     *          to std::string_view::find(). The case-insensitive branch compares every window of the haystack
     *          byte by byte with ASCII folding.
     * @par Complexity
     *      O(h * n) for the case-insensitive branch (h haystack length, n needle length); the case-sensitive
     *      branch has the complexity of std::string_view::find().
     * @param haystack      Text to search.
     * @param needle        Fragment to look for; an empty needle always matches.
     * @param caseSensitive False folds ASCII letters.
     * @return True if @p needle occurs in @p haystack.
     */
    [[nodiscard]] inline bool containsText(std::string_view haystack, std::string_view needle,
                                           bool caseSensitive = true) noexcept
    {
        if (needle.empty()) return true;
        if (needle.size() > haystack.size()) return false;
        if (caseSensitive) return haystack.find(needle) != std::string_view::npos;
        for (std::size_t i = 0; i + needle.size() <= haystack.size(); ++i) {
            std::size_t k = 0;
            while (k < needle.size() && asciiLower(haystack[i + k]) == asciiLower(needle[k])) ++k;
            if (k == needle.size()) return true;
        }
        return false;
    }
} // namespace TK4CPP::Utility
