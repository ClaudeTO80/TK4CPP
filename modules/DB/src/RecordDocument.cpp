/**
 * @file RecordDocument.cpp
 * @brief Implementation of the RecordDocument base class.
 */
#include "TK4CPP/DB/RecordDocument.h"

#include <utility>

#include "FileIO.h"

namespace TK4CPP::DB {

namespace {

/** @brief Adds the file name in front of the message of an error. */
Error withPath(Error error, const std::filesystem::path& path) {
    error.message = path.string() + ": " + error.message;
    return error;
}

/** @brief The error for a null shared document. */
Error nullDocument(const char* role) {
    return Error{ErrorCode::InvalidArgument, std::string("the ") + role + " document is null"};
}

} // namespace

Result<void> RecordDocument::readFromText(std::string_view text) {
    auto parsed = parse(text);
    if (!parsed) {
        return std::unexpected(parsed.error());
    }
    records_ = std::move(*parsed);  // only reached on success: the records are unchanged on failure
    return {};
}

Result<std::string> RecordDocument::writeToText() const {
    return serialize(records_);
}

Result<void> RecordDocument::readFromFile(const std::filesystem::path& path) {
    auto text = detail::readWholeFile(path);
    if (!text) {
        return std::unexpected(text.error());
    }
    auto read = readFromText(*text);
    if (!read) {
        return std::unexpected(withPath(read.error(), path));
    }
    return {};
}

Result<void> RecordDocument::writeToFile(const std::filesystem::path& path) const {
    auto text = writeToText();
    if (!text) {
        return std::unexpected(withPath(text.error(), path));
    }
    return detail::writeFileAtomic(path, *text);
}

Result<void> RecordDocument::readFrom(const RecordDocument& source) {
    records_ = source.records_;
    return {};
}

Result<void> RecordDocument::readFrom(const std::shared_ptr<const RecordDocument>& source) {
    if (!source) {
        return std::unexpected(nullDocument("source"));
    }
    return readFrom(*source);
}

Result<void> RecordDocument::writeTo(RecordDocument& target) const {
    target.records_ = records_;
    return {};
}

Result<void> RecordDocument::writeTo(const std::shared_ptr<RecordDocument>& target) const {
    if (!target) {
        return std::unexpected(nullDocument("target"));
    }
    return writeTo(*target);
}

const std::vector<Record>& RecordDocument::records() const noexcept {
    return records_;
}

void RecordDocument::setRecords(std::vector<Record> records) noexcept {
    records_ = std::move(records);
}

} // namespace TK4CPP::DB
