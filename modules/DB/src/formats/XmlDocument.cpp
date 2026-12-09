/**
 * @file XmlDocument.cpp
 * @brief Implementation of XmlDocument: conversion between libxml2 element trees and record lists.
 * @details Built only with TK4CPP_XML_BACKEND=LIBXML2 (see CMakeLists.txt).
 */
#include "TK4CPP/DB/Formats/XmlDocument.h"

#include <cstddef>
#include <exception>
#include <memory>
#include <string>
#include <utility>

#include "../Convert.h"
#include "TK4CPP/XML/XmlLibxml2.h"

namespace TK4CPP::DB {

namespace {

using detail::alignValues;
using detail::cellToValue;
using detail::checkHints;
using detail::completeWithNulls;
using detail::isNull;
using detail::unionColumns;
using detail::valueToText;
using detail::withContext;

/** @brief Builds a FormatError for an XML problem; the message says what is wrong. */
Error fromXmlProblem(const std::string& message) {
    return Error{ErrorCode::FormatError, message};
}

/**
 * @brief Reads the records below the root element of a parsed document.
 * @param document A document with a root element.
 * @param options Type hints and the empty-element rule.
 */
Result<std::vector<Record>> recordsFromRoot(const XML::IXmlDocument& document, const ImportOptions& options) {
    const auto root = document.root();
    if (!root) {
        return std::unexpected(fromXmlProblem("the XML document has no root element"));
    }
    std::vector<Record> records;
    std::size_t index = 0;
    for (const auto& row : root->children()) {
        const std::string where = "record " + std::to_string(index + 1);
        Record record;
        for (const auto& cell : row->children()) {
            const std::string name = cell->name();
            if (!cell->children().empty()) {
                return std::unexpected(Error{ErrorCode::FormatError,
                                             where + ": column '" + name + "' contains nested elements"});
            }
            if (record.has(name)) {
                return std::unexpected(Error{ErrorCode::FormatError,
                                             where + ": column '" + name + "' occurs twice"});
            }
            auto value = cellToValue(cell->value(), options, name);
            if (!value) {
                return std::unexpected(withContext(value.error(), where));
            }
            record.set(name, std::move(*value));
        }
        records.push_back(std::move(record));
        ++index;
    }
    completeWithNulls(records);
    if (auto hints = checkHints(options, unionColumns(records)); !hints) {
        return std::unexpected(hints.error());
    }
    return records;
}

} // namespace

XmlDocument::XmlDocument(ImportOptions importOptions, std::string rootName, std::string rowName)
    : importOptions_(std::move(importOptions)), rootName_(std::move(rootName)), rowName_(std::move(rowName)) {}

std::string_view XmlDocument::formatName() const noexcept {
    return "xml";
}

const ImportOptions& XmlDocument::importOptions() const noexcept {
    return importOptions_;
}

const std::string& XmlDocument::rootName() const noexcept {
    return rootName_;
}

const std::string& XmlDocument::rowName() const noexcept {
    return rowName_;
}

Result<std::vector<Record>> XmlDocument::parse(std::string_view text) const {
    auto document = XML::LibXml2Document::create();
    if (!document->loadFromString(std::string(text)) || !document->root()) {
        return std::unexpected(fromXmlProblem("not a well-formed XML document with a root element"));
    }
    return recordsFromRoot(*document, importOptions_);
}

Result<std::string> XmlDocument::serialize(const std::vector<Record>& records) const {
    // The libxml2 document class throws for an invalid root name instead of returning an empty document.
    std::shared_ptr<XML::LibXml2Document> document;
    try {
        document = XML::LibXml2Document::create(rootName_);
    } catch (const std::exception&) {
        return std::unexpected(fromXmlProblem("'" + rootName_ + "' is not a valid XML element name"));
    }
    if (!document->root()) {
        return std::unexpected(fromXmlProblem("'" + rootName_ + "' is not a valid XML element name"));
    }
    const auto root = document->root();
    const std::vector<std::string> names = unionColumns(records);
    for (std::size_t index = 0; index < records.size(); ++index) {
        const std::string where = "record " + std::to_string(index + 1);
        const auto row = root->appendChild(rowName_);
        if (!row) {
            return std::unexpected(fromXmlProblem("'" + rowName_ + "' is not a valid XML element name"));
        }
        const std::vector<const Value*> aligned = alignValues(records[index], names);
        for (std::size_t column = 0; column < names.size(); ++column) {
            if (isNull(aligned[column])) {
                continue;  // NULL is an omitted element
            }
            auto text = valueToText(*aligned[column], names[column]);
            if (!text) {
                return std::unexpected(withContext(text.error(), where));
            }
            const auto cell = row->appendChild(names[column]);
            if (!cell) {
                return std::unexpected(fromXmlProblem("column '" + names[column] +
                                                      "' is not a valid XML element name"));
            }
            cell->setValue(*text);
        }
    }
    return document->saveToString();
}

} // namespace TK4CPP::DB
