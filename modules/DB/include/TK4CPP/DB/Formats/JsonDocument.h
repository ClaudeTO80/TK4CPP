/**
 * @file JsonDocument.h
 * @brief Record document in JSON: a top-level array with one object per record, each member a column.
 * @details The JSON module does the parsing and serialization. JSON carries its own types, so the type hints
 *          of ImportOptions do not apply: integers, reals, strings and null keep their JSON kind on reading.
 *          Writing maps NULL to `null` and a BLOB to an error, because JSON has no byte-string form.
 */
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "TK4CPP/DB/Export.h"
#include "TK4CPP/DB/Record.h"
#include "TK4CPP/DB/RecordDocument.h"
#include "TK4CPP/JSON/Json.h"

namespace TK4CPP::DB {

/**
 * @brief A RecordDocument read from and written to JSON text.
 * @details Reading: the top-level value must be an array; each element must be an object; each member becomes
 *          a column whose value is a number, string, boolean (stored as 0/1) or null. A member whose value is
 *          an array or an object is a FormatError. Columns missing from some objects are filled with NULL, so
 *          every record of one document has the same columns. Column order follows the key order of JSON
 *          objects, which is sorted by key.
 *
 *          Writing: every object has every column of the union of the records, and a missing value is `null`.
 */
class TK4CPP_DB_EXPORT JsonDocument final : public RecordDocument {
public:
    /**
     * @brief Creates an empty JSON document.
     * @param serializeOptions Formatting options of the JSON module used when writing (for example pretty).
     */
    explicit JsonDocument(JSON::SerializeOptions serializeOptions = {});

    /**
     * @brief Returns "json".
     * @return The format name.
     */
    [[nodiscard]] std::string_view formatName() const noexcept override;

    /**
     * @brief The serialization options given at construction.
     * @return A reference valid for the lifetime of the document.
     */
    [[nodiscard]] const JSON::SerializeOptions& serializeOptions() const noexcept;

protected:
    /**
     * @brief Parses JSON text into records.
     * @param text The JSON text; it must contain exactly one value.
     * @return The records, or FormatError (invalid JSON, not an array, an element that is not an object, or a
     *         member whose value is an array or an object).
     */
    [[nodiscard]] Result<std::vector<Record>> parse(std::string_view text) const override;

    /**
     * @brief Writes records as a JSON array of objects.
     * @param records The records.
     * @return The text, or ConversionError (a BLOB value, or a non-finite real).
     */
    [[nodiscard]] Result<std::string> serialize(const std::vector<Record>& records) const override;

private:
    JSON::SerializeOptions serializeOptions_;
};

} // namespace TK4CPP::DB
