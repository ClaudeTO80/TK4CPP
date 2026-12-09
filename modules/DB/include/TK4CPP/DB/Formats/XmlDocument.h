/**
 * @file XmlDocument.h
 * @brief Record document in XML: a root element with one child element per record, and each child element
 *        of a record is a column named after the element and valued by its text.
 * @details The libxml2 backend of the XML module does the parsing and writing. The class exists only with
 *          TK4CPP_XML_BACKEND=LIBXML2; with TINYXML2 this header is not installed and the class is not built.
 *          Attributes and text outside the elements are ignored on reading.
 */
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "TK4CPP/DB/Export.h"
#include "TK4CPP/DB/ImportOptions.h"
#include "TK4CPP/DB/Record.h"
#include "TK4CPP/DB/RecordDocument.h"

namespace TK4CPP::DB {

/**
 * @brief A RecordDocument read from and written to XML text.
 * @details Writing: each record becomes a row element; each non-NULL value a column element holding its text.
 *          NULL is an omitted element, so on reading it comes back as NULL unless ImportOptions::emptyAsNull is
 *          false and the element is present but empty. Column order on reading follows the element order of
 *          the first record and then the columns that only later records have.
 */
class TK4CPP_DB_EXPORT XmlDocument final : public RecordDocument {
public:
    /**
     * @brief Creates an empty XML document.
     * @param importOptions Type hints and the empty-element rule for reading.
     * @param rootName Name of the root element when writing.
     * @param rowName Name of the element of each record when writing.
     */
    explicit XmlDocument(ImportOptions importOptions = {}, std::string rootName = "records",
                         std::string rowName = "record");

    /**
     * @brief Returns "xml".
     * @return The format name.
     */
    [[nodiscard]] std::string_view formatName() const noexcept override;

    /**
     * @brief The import options given at construction.
     * @return A reference valid for the lifetime of the document.
     */
    [[nodiscard]] const ImportOptions& importOptions() const noexcept;

    /**
     * @brief The name of the root element used when writing.
     * @return A reference valid for the lifetime of the document.
     */
    [[nodiscard]] const std::string& rootName() const noexcept;

    /**
     * @brief The name of the element of each record used when writing.
     * @return A reference valid for the lifetime of the document.
     */
    [[nodiscard]] const std::string& rowName() const noexcept;

protected:
    /**
     * @brief Parses XML text into records.
     * @param text The XML text; it must be a well-formed document with a root element.
     * @return The records, or FormatError (not well-formed, no root element, an element nested inside a column,
     *         or a column that occurs twice in one record), InvalidArgument (a hint names a column that does not
     *         occur) or ConversionError (a cell that does not fit its column type).
     */
    [[nodiscard]] Result<std::vector<Record>> parse(std::string_view text) const override;

    /**
     * @brief Writes records as an XML document.
     * @param records The records; their columns are unioned in order of first appearance.
     * @return The text, or FormatError (a root, row or column name that is not a valid XML name), or
     *         ConversionError (a BLOB value, or a non-finite real).
     */
    [[nodiscard]] Result<std::string> serialize(const std::vector<Record>& records) const override;

private:
    ImportOptions importOptions_;
    std::string rootName_;
    std::string rowName_;
};

} // namespace TK4CPP::DB
