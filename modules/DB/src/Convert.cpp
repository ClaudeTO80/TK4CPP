/**
 * @file Convert.cpp
 * @brief Implementation of the internal conversion helpers in Convert.h.
 */
#include "Convert.h"

#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <locale>
#include <sstream>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>

namespace TK4CPP::DB::detail {

Error withContext(Error error, const std::string& where) {
    error.message = where + ": " + error.message;
    return error;
}

bool isNull(const Value* value) noexcept {
    return value == nullptr || std::holds_alternative<std::monostate>(*value);
}

std::vector<std::string> unionColumns(const std::vector<Record>& records) {
    std::vector<std::string> names;
    std::unordered_set<std::string> seen;
    for (const Record& record : records) {
        for (const std::string& name : record.columns()) {
            if (seen.insert(name).second) {
                names.push_back(name);
            }
        }
    }
    return names;
}

void completeWithNulls(std::vector<Record>& records) {
    const std::vector<std::string> names = unionColumns(records);
    for (Record& record : records) {
        for (const std::string& name : names) {
            if (!record.has(name)) {
                record.set(name, Value{});
            }
        }
    }
}

std::vector<const Value*> alignValues(const Record& record, const std::vector<std::string>& names) {
    std::unordered_map<std::string_view, const Value*> index;
    const std::vector<std::string>& columns = record.columns();
    for (std::size_t i = 0; i < columns.size(); ++i) {
        index.emplace(columns[i], &record.value(i));
    }
    std::vector<const Value*> aligned;
    aligned.reserve(names.size());
    for (const std::string& name : names) {
        const auto it = index.find(name);
        aligned.push_back(it == index.end() ? nullptr : it->second);
    }
    return aligned;
}

Result<std::string> valueToText(const Value& value, const std::string& column) {
    if (const auto* integer = std::get_if<std::int64_t>(&value)) {
        return std::to_string(*integer);
    }
    if (const auto* real = std::get_if<double>(&value)) {
        if (!std::isfinite(*real)) {
            return std::unexpected(Error{ErrorCode::ConversionError,
                                         "column '" + column + "': a non-finite real has no text form"});
        }
        char buffer[64];
        const auto [end, ec] = std::to_chars(buffer, buffer + sizeof buffer, *real);
        if (ec != std::errc{}) {
            return std::unexpected(Error{ErrorCode::ConversionError,
                                         "column '" + column + "': the real does not fit the buffer"});
        }
        return std::string(buffer, end);
    }
    if (const auto* text = std::get_if<std::string>(&value)) {
        return *text;
    }
    return std::unexpected(Error{ErrorCode::ConversionError,
                                 "column '" + column + "': a BLOB has no text form"});
}

ColumnType hintFor(const ImportOptions& options, const std::string& column) {
    const auto it = options.types.find(column);
    return it == options.types.end() ? ColumnType::Text : it->second;
}

Result<void> checkHints(const ImportOptions& options, const std::vector<std::string>& columns) {
    for (const auto& [name, type] : options.types) {
        (void)type;
        bool found = false;
        for (const std::string& column : columns) {
            if (column == name) {
                found = true;
                break;
            }
        }
        if (!found) {
            return std::unexpected(Error{ErrorCode::InvalidArgument,
                                         "type hint for '" + name + "': no such column in the input"});
        }
    }
    return {};
}

Result<Value> textToValue(std::string_view text, ColumnType type, const std::string& column) {
    const auto fail = [&](const char* what) {
        return std::unexpected(Error{ErrorCode::ConversionError,
                                     "column '" + column + "': '" + std::string(text) + "' is not " + what});
    };
    switch (type) {
        case ColumnType::Text:
            return Value{std::string(text)};
        case ColumnType::Integer: {
            std::int64_t number = 0;
            const char* first = text.data();
            const char* last = first + text.size();
            const auto [ptr, ec] = std::from_chars(first, last, number);
            if (ec != std::errc{} || ptr != last || text.empty()) {
                return fail("an integer");
            }
            return Value{number};
        }
        case ColumnType::Real: {
            std::istringstream in{std::string(text)};
            in.imbue(std::locale::classic());
            double number = 0.0;
            in >> number;
            if (in.fail() || !in.eof() || !std::isfinite(number)) {
                return fail("a finite real number");
            }
            return Value{number};
        }
        case ColumnType::Boolean: {
            std::string lowered(text);
            for (char& c : lowered) {
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            }
            if (lowered == "1" || lowered == "true") {
                return Value{std::int64_t{1}};
            }
            if (lowered == "0" || lowered == "false") {
                return Value{std::int64_t{0}};
            }
            return fail("a boolean (0, 1, true or false)");
        }
    }
    return fail("a known type");
}

Result<Value> cellToValue(std::string_view text, const ImportOptions& options, const std::string& column) {
    if (options.emptyAsNull && text.empty()) {
        return Value{};
    }
    return textToValue(text, hintFor(options, column), column);
}

} // namespace TK4CPP::DB::detail
