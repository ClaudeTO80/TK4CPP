/**
 * @file JsonDocument.cpp
 * @brief Implementation of JsonDocument: conversion between JSON values and record lists.
 */
#include "TK4CPP/DB/Formats/JsonDocument.h"

#include <cmath>
#include <cstdint>
#include <string>
#include <utility>
#include <variant>

#include "../Convert.h"

namespace TK4CPP::DB {

namespace {

using detail::alignValues;
using detail::completeWithNulls;
using detail::isNull;
using detail::unionColumns;
using detail::withContext;

/** @brief Converts a JSON member to a value; arrays and objects are not columns. */
Result<Value> jsonToValue(const JSON::Value& json, const std::string& key) {
    const auto fail = [&](const char* what) {
        return std::unexpected(Error{ErrorCode::FormatError, "member '" + key + "': " + what});
    };
    if (json.isNull()) {
        return Value{};
    }
    if (json.isBool()) {
        auto flag = json.asBool();
        if (!flag) {
            return fail("not readable as a boolean");
        }
        return Value{std::int64_t{*flag ? 1 : 0}};
    }
    if (json.isInteger()) {
        auto number = json.asInt64();
        if (!number) {
            return fail("not readable as an integer");
        }
        return Value{*number};
    }
    if (json.isReal()) {
        auto number = json.asDouble();
        if (!number) {
            return fail("not readable as a real");
        }
        return Value{*number};
    }
    if (json.isString()) {
        auto text = json.asString();
        if (!text) {
            return fail("not readable as a string");
        }
        return Value{std::move(*text)};
    }
    return fail("arrays and objects cannot be stored in a column");
}

/** @brief Converts a value to JSON; a BLOB or a non-finite real is an error. */
Result<JSON::Value> valueToJson(const Value* value, const std::string& column) {
    if (isNull(value)) {
        return JSON::Value{};
    }
    if (const auto* integer = std::get_if<std::int64_t>(value)) {
        return JSON::Value{*integer};
    }
    if (const auto* real = std::get_if<double>(value)) {
        if (!std::isfinite(*real)) {
            return std::unexpected(Error{ErrorCode::ConversionError,
                                         "column '" + column + "': a non-finite real has no JSON form"});
        }
        return JSON::Value{*real};
    }
    if (const auto* text = std::get_if<std::string>(value)) {
        return JSON::Value{*text};
    }
    return std::unexpected(Error{ErrorCode::ConversionError,
                                 "column '" + column + "': a BLOB has no JSON form"});
}

/**
 * @brief Reads the records of a parsed JSON value: an array of objects.
 * @param document The parsed value.
 */
Result<std::vector<Record>> recordsFromJsonValue(const JSON::Value& document) {
    auto array = document.asArray();
    if (!array) {
        return std::unexpected(Error{ErrorCode::FormatError, "the JSON document must be an array of objects"});
    }
    std::vector<Record> records;
    records.reserve(array->get().size());
    std::size_t index = 0;
    for (const JSON::Value& item : array->get()) {
        const std::string where = "element " + std::to_string(index + 1);
        auto object = item.asObject();
        if (!object) {
            return std::unexpected(Error{ErrorCode::FormatError, where + ": not an object"});
        }
        Record record;
        for (const auto& [key, member] : object->get()) {
            auto value = jsonToValue(member, key);
            if (!value) {
                return std::unexpected(withContext(value.error(), where));
            }
            record.set(key, std::move(*value));
        }
        records.push_back(std::move(record));
        ++index;
    }
    completeWithNulls(records);
    return records;
}

/**
 * @brief Builds a JSON array of objects from records.
 * @param records The records; every object gets every column of their union.
 */
Result<JSON::Value> jsonFromRecords(const std::vector<Record>& records) {
    const std::vector<std::string> names = unionColumns(records);
    JSON::Value::Array rows;
    rows.reserve(records.size());
    for (const Record& record : records) {
        const std::vector<const Value*> aligned = alignValues(record, names);
        JSON::Value::Object object;
        for (std::size_t column = 0; column < names.size(); ++column) {
            auto json = valueToJson(aligned[column], names[column]);
            if (!json) {
                return std::unexpected(json.error());
            }
            object.emplace(names[column], std::move(*json));
        }
        rows.emplace_back(std::move(object));
    }
    return JSON::Value{std::move(rows)};
}

} // namespace

JsonDocument::JsonDocument(JSON::SerializeOptions serializeOptions)
    : serializeOptions_(serializeOptions) {}

std::string_view JsonDocument::formatName() const noexcept {
    return "json";
}

const JSON::SerializeOptions& JsonDocument::serializeOptions() const noexcept {
    return serializeOptions_;
}

Result<std::vector<Record>> JsonDocument::parse(std::string_view text) const {
    auto document = JSON::parse(text);
    if (!document) {
        return std::unexpected(Error{ErrorCode::FormatError, document.error().message});
    }
    return recordsFromJsonValue(*document);
}

Result<std::string> JsonDocument::serialize(const std::vector<Record>& records) const {
    auto document = jsonFromRecords(records);
    if (!document) {
        return std::unexpected(document.error());
    }
    return JSON::serialize(*document, serializeOptions_);
}

} // namespace TK4CPP::DB
