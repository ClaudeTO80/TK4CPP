/**
 * @file CsvDocument.h
 * @brief Record document in CSV: a header row names the columns, every cell is text, and the hints of
 *        ImportOptions give the cells their types.
 * @details The CSV module does the parsing and writing. Reading uses the CSV module's options (separator,
 *          quote, encoding, ragged rows); writing always puts a header row first.
 */
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "TK4CPP/CSV/Table.h"
#include "TK4CPP/DB/Export.h"
#include "TK4CPP/DB/ImportOptions.h"
#include "TK4CPP/DB/Record.h"
#include "TK4CPP/DB/RecordDocument.h"

namespace TK4CPP::DB {

/**
 * @brief A RecordDocument read from and written to CSV text.
 * @details A cell that is missing from a short row becomes NULL, and the header defines the columns of
 *          every record. NULL is written as an empty cell, so an empty string and NULL are not told apart
 *          on reading unless ImportOptions::emptyAsNull is false.
 */
class TK4CPP_DB_EXPORT CsvDocument final : public RecordDocument {
public:
    /**
     * @brief Creates an empty CSV document.
     * @param importOptions Type hints and the empty-cell rule for reading.
     * @param parseOptions Separator, quote, encoding and ragged-row options of the CSV module.
     */
    explicit CsvDocument(ImportOptions importOptions = {}, CSV::ParseOptions parseOptions = {});

    /**
     * @brief Returns "csv".
     * @return The format name.
     */
    [[nodiscard]] std::string_view formatName() const noexcept override;

    /**
     * @brief The import options given at construction.
     * @return A reference valid for the lifetime of the document.
     */
    [[nodiscard]] const ImportOptions& importOptions() const noexcept;

    /**
     * @brief The CSV options given at construction.
     * @return A reference valid for the lifetime of the document.
     */
    [[nodiscard]] const CSV::ParseOptions& parseOptions() const noexcept;

protected:
    /**
     * @brief Parses CSV text with a header row into records.
     * @param text The CSV text.
     * @return The records, or FormatError (no header, duplicate or empty names, a row wider than the header),
     *         InvalidArgument (a hint for a missing column) or ConversionError (a cell that does not fit its
     *         column type; the message gives the row and column).
     */
    [[nodiscard]] Result<std::vector<Record>> parse(std::string_view text) const override;

    /**
     * @brief Writes records as CSV text with a header row.
     * @param records The records; their columns are unioned in order of first appearance.
     * @return The text, or ConversionError (a BLOB value, or a non-finite real), or InvalidArgument (records
     *         without columns).
     */
    [[nodiscard]] Result<std::string> serialize(const std::vector<Record>& records) const override;

private:
    ImportOptions importOptions_;
    CSV::ParseOptions parseOptions_;
};

} // namespace TK4CPP::DB
