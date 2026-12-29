/**
 * @file Document.h
 * @brief In-memory .properties document: read, edit, manipulate and write Java-style property files.
 *
 * @details Syntax accepted by parse() and load(), which is the format of java.util.Properties:
 * - One entry per logical line: a key, then a separator (the first unescaped `=` or `:`, or whitespace),
 *   then the value. Whitespace around the separator is ignored, so `key=v`, `key:v`, `key v` and
 *   `key   =   v` are the same entry. The value is everything after the separator, so `url=a=b` gives `a=b`.
 * - A line whose first non-blank character is `#` or `!` is a comment. Blank lines are ignored.
 * - A line ending in an odd number of backslashes continues on the next line. The leading whitespace of the
 *   continuation line is dropped; the trailing whitespace before the backslash is kept. A comment line never
 *   continues.
 * - Escapes: `\t \n \r \f \\ \uXXXX`. A backslash before any other character gives that character, so `\=`,
 *   `\:`, `\ `, `\#` are valid. A high surrogate `\uD83D` must be followed by a low surrogate `\uDE00`;
 *   the pair becomes one code point.
 * - A UTF-8 byte order mark at the start is ignored. Other text is taken as bytes; `\u` escapes produce UTF-8.
 *
 * @details Layout is preserved. Comments, blank lines, the line ending in use and the original text of every
 *          entry that is not changed are written back byte for byte. A changed value is rewritten as `key=value`
 *          in its original place, a new key is appended at the end, and a removed key loses its line (and any
 *          continuation lines it had).
 *
 * @details Duplicate keys follow java.util.Properties: the last occurrence wins. set() changes the last
 *          occurrence; earlier occurrences stay in the text but are not visible. remove() deletes all occurrences.
 *
 * @note Not thread-safe. Concurrent reads are safe; any write needs external synchronization.
 */
#pragma once

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

#include "TK4CPP/PropertiesFile/Error.h"
#include "TK4CPP/PropertiesFile/Export.h"

namespace TK4CPP::PropertiesFile {

namespace detail {
/// Helper that makes static_assert depend on the template parameter.
template <class>
inline constexpr bool always_false = false;
} // namespace detail

/**
 * @brief Ordered, editable collection of properties read from or written to a .properties text.
 * @details Entries and the text of comments and blank lines are kept in document order. Lookup goes through an
 *          index from key to the position of its last occurrence, rebuilt only when remove() shifts positions.
 * @note Copy and move are the defaults; the document holds no references into itself.
 */
class TK4CPP_PROPERTIESFILE_EXPORT Document {
public:
    // ---- Factories --------------------------------------------------

    /**
     * @brief Parse properties text.
     * @details The text is kept as the document's layout, so serialize() returns it unchanged until an edit is made.
     * @param text Complete text of a properties file.
     * @return The document, or a ParseError whose message names the offending line.
     */
    [[nodiscard]] static Result<Document> parse(std::string_view text);

    /**
     * @brief Read and parse a properties file.
     * @param path File to read. It is opened in binary mode.
     * @return The document, or an IoError if the file cannot be read, or a ParseError from parse().
     */
    [[nodiscard]] static Result<Document> load(const std::filesystem::path& path);

    // ---- Output -----------------------------------------------------

    /**
     * @brief Produce the text of the document.
     * @details Untouched elements are emitted as they were read. A line break is inserted only where a new
     *          element follows text that does not end with one, so a file without a final line break keeps
     *          that form until something is appended after it.
     * @return The complete text.
     */
    [[nodiscard]] std::string serialize() const;

    /**
     * @brief Write the document to a file, replacing it.
     * @details The text goes to `<path>.tmp` first and is then renamed over @p path, so a failed write does not
     *          leave a truncated file behind. The parent directory must already exist.
     * @param path Destination file.
     * @return Success, or an IoError if the temporary file cannot be written or renamed.
     */
    [[nodiscard]] Result<void> save(const std::filesystem::path& path) const;

    // ---- Queries ----------------------------------------------------

    /**
     * @brief True if the key is present.
     * @param key Key to look up.
     * @return true if at least one entry has this key.
     */
    [[nodiscard]] bool contains(std::string_view key) const;

    /**
     * @brief Value of a key, as text.
     * @param key Key to look up.
     * @return The value, or std::nullopt if the key is absent.
     */
    [[nodiscard]] std::optional<std::string> get(std::string_view key) const;

    /**
     * @brief Value of a key, or a fallback.
     * @param key      Key to look up.
     * @param fallback Returned when the key is absent.
     * @return The value, or @p fallback.
     */
    [[nodiscard]] std::string getOr(std::string_view key, std::string fallback) const;

    /**
     * @brief Value of a key converted to type T.
     * @details Supported types:
     *          - `std::string`: the text as stored.
     *          - `bool`: `true`, `yes`, `on`, `1` or `false`, `no`, `off`, `0`, compared without case.
     *          - arithmetic types: the whole text must be a number in the form accepted by std::from_chars
     *            (no leading `+`, no surrounding spaces).
     * @tparam T One of the supported types above.
     * @param key Key to look up.
     * @return The converted value, or a KeyNotFound or ConversionError.
     */
    template <class T>
    [[nodiscard]] Result<T> as(std::string_view key) const {
        const std::optional<std::string> raw = get(key);
        if (!raw)
            return std::unexpected(Error{ErrorCode::KeyNotFound, "key not found: " + std::string(key)});

        if constexpr (std::is_same_v<T, std::string>) {
            return *raw;
        } else if constexpr (std::is_same_v<T, bool>) {
            std::string word = *raw;
            std::transform(word.begin(), word.end(), word.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (word == "true" || word == "yes" || word == "on" || word == "1")
                return true;
            if (word == "false" || word == "no" || word == "off" || word == "0")
                return false;
            return std::unexpected(Error{ErrorCode::ConversionError,
                                         "not a boolean: '" + *raw + "' for key " + std::string(key)});
        } else if constexpr (std::is_arithmetic_v<T>) {
            T value{};
            const char* first = raw->data();
            const char* last  = first + raw->size();
            const auto [ptr, ec] = std::from_chars(first, last, value);
            if (raw->empty() || ec != std::errc{} || ptr != last)
                return std::unexpected(Error{ErrorCode::ConversionError,
                                             "not a number: '" + *raw + "' for key " + std::string(key)});
            return value;
        } else {
            static_assert(detail::always_false<T>, "PropertiesFile::Document::as<T>: unsupported type");
        }
    }

    /**
     * @brief Keys in document order, each once.
     * @details A key with several occurrences is listed at the position of its last one.
     * @return A new vector of keys.
     */
    [[nodiscard]] std::vector<std::string> keys() const;

    /**
     * @brief Key/value pairs in document order, each key once.
     * @return A new vector of pairs. Values are the effective ones (last occurrence).
     */
    [[nodiscard]] std::vector<std::pair<std::string, std::string>> entries() const;

    /**
     * @brief Number of distinct keys.
     * @return The count of keys, not of lines.
     */
    [[nodiscard]] std::size_t size() const noexcept;

    /**
     * @brief True if the document has no entries. Comments and blank lines do not count.
     * @return The result of the test.
     */
    [[nodiscard]] bool empty() const noexcept;

    // ---- Mutators ---------------------------------------------------

    /**
     * @brief Set the value of a key, adding the key at the end if it is new.
     * @details An existing key keeps its line position; its line is rewritten as `key=value` with the escapes
     *          that the format needs. The key and value are escaped when written, so any text is accepted.
     * @param key   Must not be empty.
     * @param value Value text.
     * @return Success, or InvalidKey if @p key is empty.
     */
    [[nodiscard]] Result<void> set(std::string_view key, std::string_view value);

    /**
     * @brief Remove every occurrence of a key.
     * @details The lines of the removed entries are deleted, together with their continuation lines. Comments
     *          and blank lines stay.
     * @param key Key to remove.
     * @return true if the key existed.
     */
    bool remove(std::string_view key);

    /**
     * @brief Remove all entries. Comments and blank lines are removed too.
     */
    void clear() noexcept;

    /**
     * @brief Copy the entries of another document into this one.
     * @details Entries are taken in the order of @p other. New keys are appended. For a key already present,
     *          the value is replaced if @p overwrite is true and kept otherwise.
     * @param other     Source document. It is not changed.
     * @param overwrite Whether existing keys take the value from @p other.
     */
    void merge(const Document& other, bool overwrite = true);

private:
    /// One line of the text, or one logical line holding an entry.
    struct Element {
        bool        isEntry  = false; ///< True for key/value entries; false for comments and blank lines.
        std::string text;             ///< Original text, including the line terminator. Empty for new entries.
        std::string key;              ///< Unescaped key (entries only).
        std::string value;            ///< Unescaped value (entries only).
        bool        modified = false; ///< True when the entry must be written from key and value.
    };

    /// Set or append an entry without validating the key.
    void assign(std::string key, std::string value);

    /// Rebuild index_ from elements_ after positions have changed.
    void rebuildIndex();

    /// Elements in document order.
    std::vector<Element>                       elements_;
    /// Key to the position of its last occurrence in elements_.
    std::unordered_map<std::string, std::size_t> index_;
    /// Line terminator used for lines written by the document ("\n", "\r\n" or "\r").
    std::string                                lineEnding_ = "\n";
};

} // namespace TK4CPP::PropertiesFile
