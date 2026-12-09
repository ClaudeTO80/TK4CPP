/**
 * @file RecordDocument.h
 * @brief Base class of the record documents (CSV, JSON, XML): a format-neutral list of records that can be
 *        read from and written to text and files, and copied to and from other documents of any format.
 * @details A document owns its records. The format is only in the text conversion, which derived classes
 *          provide through the protected hooks parse() and serialize(). Text access, file access, error
 *          context and the copy between documents are implemented once here (non-virtual interface).
 *
 *          Transfer between documents copies the records. Because the state is the record list and not the
 *          format's tree, a document reads from any other document, so the number of conversions grows with
 *          the number of formats, not with their pairs.
 *
 *          A document whose parse() fails keeps its records unchanged.
 */
#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "TK4CPP/DB/Error.h"
#include "TK4CPP/DB/Export.h"
#include "TK4CPP/DB/Record.h"

namespace TK4CPP::DB {

/**
 * @brief Abstract document of records, specialised per text format.
 */
class TK4CPP_DB_EXPORT RecordDocument {
public:
    RecordDocument() = default;
    RecordDocument(const RecordDocument&) = default;
    RecordDocument(RecordDocument&&) noexcept = default;
    RecordDocument& operator=(const RecordDocument&) = default;
    RecordDocument& operator=(RecordDocument&&) noexcept = default;
    virtual ~RecordDocument() = default;

    /**
     * @brief Short name of the format, for messages (for example "csv").
     * @return A string with static storage duration.
     */
    [[nodiscard]] virtual std::string_view formatName() const noexcept = 0;

    /**
     * @brief Replaces the records with the records parsed from text.
     * @param text The complete text, in the format of the document.
     * @return Success, or the error of parse(). On failure the records are unchanged.
     */
    [[nodiscard]] Result<void> readFromText(std::string_view text);

    /**
     * @brief The records written as text in the format of the document.
     * @return The text, or the error of serialize().
     */
    [[nodiscard]] Result<std::string> writeToText() const;

    /**
     * @brief Replaces the records with the content of a file.
     * @param path The file to read.
     * @return Success, or IoError if the file cannot be read, or the error of readFromText() with the file
     *         name in front of its message. On failure the records are unchanged.
     */
    [[nodiscard]] Result<void> readFromFile(const std::filesystem::path& path);

    /**
     * @brief Writes the records to a file, replacing its contents.
     * @param path The file to write.
     * @return Success, or the error of writeToText(), or IoError. The text goes to `<path>.tmp` first, so a
     *         failure keeps the previous file.
     */
    [[nodiscard]] Result<void> writeToFile(const std::filesystem::path& path) const;

    /**
     * @brief Replaces the records with a copy of the records of another document, of any format.
     * @param source The document to copy from. It may be this document itself.
     * @return Success.
     */
    [[nodiscard]] Result<void> readFrom(const RecordDocument& source);

    /**
     * @brief Replaces the records with a copy of the records of a shared document.
     * @param source The document to copy from; the pointer is not kept.
     * @return Success, or InvalidArgument if the pointer is null.
     */
    [[nodiscard]] Result<void> readFrom(const std::shared_ptr<const RecordDocument>& source);

    /**
     * @brief Replaces the records of another document with a copy of this document's records.
     * @param target The document to write into.
     * @return Success.
     */
    [[nodiscard]] Result<void> writeTo(RecordDocument& target) const;

    /**
     * @brief Replaces the records of a shared document with a copy of this document's records.
     * @param target The document to write into; the pointer is not kept.
     * @return Success, or InvalidArgument if the pointer is null.
     */
    [[nodiscard]] Result<void> writeTo(const std::shared_ptr<RecordDocument>& target) const;

    /**
     * @brief The records of the document.
     * @return A reference valid until the document is changed.
     */
    [[nodiscard]] const std::vector<Record>& records() const noexcept;

    /**
     * @brief Replaces the records without any conversion.
     * @param records The new records.
     */
    void setRecords(std::vector<Record> records) noexcept;

protected:
    /**
     * @brief Converts the text of the document into records.
     * @param text The complete text.
     * @return The records, or FormatError (or another error) describing the problem.
     * @note Called by readFromText(). Must not change the document.
     */
    [[nodiscard]] virtual Result<std::vector<Record>> parse(std::string_view text) const = 0;

    /**
     * @brief Converts records into the text of the document.
     * @param records The records to write.
     * @return The text, or ConversionError for values the format cannot represent.
     * @note Called by writeToText().
     */
    [[nodiscard]] virtual Result<std::string> serialize(const std::vector<Record>& records) const = 0;

private:
    std::vector<Record> records_;
};

} // namespace TK4CPP::DB
