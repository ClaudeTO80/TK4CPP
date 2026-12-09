/**
 * @file DbJsonDocumentTest.cpp
 * @brief GoogleTest suite for JsonDocument: text and file round trips, JSON types, errors, formatting, and
 *        copies between CSV and JSON documents.
 */
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <map>
#include <optional>
#include <random>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "TK4CPP/DB/Formats/CsvDocument.h"
#include "TK4CPP/DB/Formats/JsonDocument.h"
#include "TK4CPP/DB/ImportOptions.h"

using namespace TK4CPP;

namespace {

using Columns = std::map<std::string, DB::Value, std::less<>>;

/** @brief Column name to value map of one record, for comparisons. */
Columns asMap(const DB::Record& record) {
    Columns columns;
    for (std::size_t i = 0; i < record.size(); ++i) {
        columns.emplace(record.columns()[i], record.value(i));
    }
    return columns;
}

/** @brief The maps of a list of records, in order. */
std::vector<Columns> asMaps(const std::vector<DB::Record>& records) {
    std::vector<Columns> maps;
    for (const DB::Record& record : records) {
        maps.push_back(asMap(record));
    }
    return maps;
}

/** @brief Two records: a text with a comma, quotes and a line break, and one row of NULLs. */
std::vector<DB::Record> sample() {
    DB::Record first;
    first.set("id", std::int64_t{1})
        .set("name", std::string("Ann, \"A\""))
        .set("score", 1.5)
        .set("note", std::string("line1\nline2"));
    DB::Record second;
    second.set("id", std::int64_t{2})
        .set("name", std::string("Bob"))
        .set("score", std::optional<double>{})
        .set("note", std::optional<std::string>{});
    return {first, second};
}

/** @brief Hints for the CSV side of the copy tests: CSV is text, so the types come from the hints. */
DB::ImportOptions sampleHints() {
    DB::ImportOptions options;
    options.types = {{"id", DB::ColumnType::Integer}, {"score", DB::ColumnType::Real}};
    return options;
}

/** @brief A fresh directory for a test's files, removed by the caller. */
std::filesystem::path freshDirectory() {
    const auto path = std::filesystem::temp_directory_path() /
                      ("tk4cpp_jsondoc_" + std::to_string(std::random_device{}()));
    std::filesystem::create_directories(path);
    return path;
}

} // namespace

TEST(DbJsonDocument, FormatNameIsJson) {
    EXPECT_EQ(DB::JsonDocument{}.formatName(), "json");
}

TEST(DbJsonDocument, TextRoundTripKeepsTypesAndNulls) {
    DB::JsonDocument writer;
    writer.setRecords(sample());
    auto text = writer.writeToText();
    ASSERT_TRUE(text.has_value()) << text.error().message;

    DB::JsonDocument reader;
    auto read = reader.readFromText(*text);
    ASSERT_TRUE(read.has_value()) << read.error().message;
    EXPECT_EQ(asMaps(reader.records()), asMaps(sample()));
}

TEST(DbJsonDocument, FileRoundTripKeepsTypesAndNulls) {
    const auto dir = freshDirectory();
    const auto path = dir / "people.json";

    DB::JsonDocument writer;
    writer.setRecords(sample());
    ASSERT_TRUE(writer.writeToFile(path).has_value());

    DB::JsonDocument reader;
    auto read = reader.readFromFile(path);
    ASSERT_TRUE(read.has_value()) << read.error().message;
    EXPECT_EQ(asMaps(reader.records()), asMaps(sample()));

    std::filesystem::remove_all(dir);
}

TEST(DbJsonDocument, MissingFileIsIoError) {
    DB::JsonDocument document;
    auto read = document.readFromFile("/nonexistent-tk4cpp-jsondoc/none.json");
    ASSERT_FALSE(read.has_value());
    EXPECT_EQ(read.error().code, DB::ErrorCode::IoError);
}

TEST(DbJsonDocument, PrettyOptionAddsLineBreaksAndCompactIsOneLine) {
    DB::JsonDocument compact;
    compact.setRecords(sample());
    auto compactText = compact.writeToText();
    ASSERT_TRUE(compactText.has_value());
    EXPECT_EQ(compactText->find('\n'), std::string::npos) << *compactText;

    JSON::SerializeOptions pretty;
    pretty.pretty = true;
    DB::JsonDocument document(pretty);
    EXPECT_TRUE(document.serializeOptions().pretty);
    document.setRecords(sample());
    auto prettyText = document.writeToText();
    ASSERT_TRUE(prettyText.has_value());
    EXPECT_NE(prettyText->find('\n'), std::string::npos) << *prettyText;

    DB::JsonDocument reader;
    ASSERT_TRUE(reader.readFromText(*prettyText).has_value());
    EXPECT_EQ(asMaps(reader.records()), asMaps(sample()));
}

TEST(DbJsonDocument, NumbersKeepTheirJsonTypeWithoutHints) {
    DB::JsonDocument document;
    ASSERT_TRUE(document.readFromText(R"([{"id":7,"score":2.5,"name":"x"}])").has_value());
    ASSERT_EQ(document.records().size(), 1u);
    const DB::Record& record = document.records()[0];
    EXPECT_EQ(record.get<std::int64_t>("id").value(), 7);
    EXPECT_DOUBLE_EQ(record.get<double>("score").value(), 2.5);
    EXPECT_EQ(record.get<std::string>("name").value(), "x");
}

TEST(DbJsonDocument, MissingColumnsAreFilledWithNull) {
    DB::JsonDocument document;
    ASSERT_TRUE(document.readFromText(R"([{"a":1},{"b":"two"}])").has_value());
    ASSERT_EQ(document.records().size(), 2u);
    for (const DB::Record& record : document.records()) {
        EXPECT_EQ(record.size(), 2u) << "every record has the columns of the union";
    }
    EXPECT_FALSE(document.records()[0].get<std::optional<std::string>>("b")->has_value());
    EXPECT_FALSE(document.records()[1].get<std::optional<std::int64_t>>("a")->has_value());
}

TEST(DbJsonDocument, NotAnArrayIsFormatError) {
    DB::JsonDocument document;
    auto result = document.readFromText("{}");
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, DB::ErrorCode::FormatError);
}

TEST(DbJsonDocument, ElementThatIsNotAnObjectIsFormatError) {
    DB::JsonDocument document;
    auto result = document.readFromText("[1]");
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, DB::ErrorCode::FormatError);
    EXPECT_NE(result.error().message.find("element 1"), std::string::npos) << result.error().message;
}

TEST(DbJsonDocument, NestedMemberIsFormatError) {
    DB::JsonDocument document;
    auto result = document.readFromText(R"([{"a":[1]}])");
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, DB::ErrorCode::FormatError);
}

TEST(DbJsonDocument, InvalidJsonIsFormatErrorAndKeepsRecords) {
    DB::JsonDocument document;
    document.setRecords(sample());
    auto result = document.readFromText("[{\"a\":1},");
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, DB::ErrorCode::FormatError);
    EXPECT_EQ(asMaps(document.records()), asMaps(sample())) << "a failed read must keep the records unchanged";
}

TEST(DbJsonDocument, BlobHasNoJsonFormAndIsConversionError) {
    DB::Record record;
    record.set("blob", DB::Blob{std::byte{1}, std::byte{2}});
    DB::JsonDocument document;
    document.setRecords({record});
    auto text = document.writeToText();
    ASSERT_FALSE(text.has_value());
    EXPECT_EQ(text.error().code, DB::ErrorCode::ConversionError);
}

TEST(DbJsonDocument, NonFiniteRealIsConversionError) {
    DB::Record record;
    record.set("x", std::numeric_limits<double>::infinity());
    DB::JsonDocument document;
    document.setRecords({record});
    auto text = document.writeToText();
    ASSERT_FALSE(text.has_value());
    EXPECT_EQ(text.error().code, DB::ErrorCode::ConversionError);
}

TEST(DbJsonDocument, CsvToJsonAndBackKeepsEveryRecord) {
    // CSV text, read with hints, copied into a JSON document, then copied back into a CSV document.
    DB::CsvDocument csv(sampleHints());
    csv.setRecords(sample());
    auto csvText = csv.writeToText();
    ASSERT_TRUE(csvText.has_value()) << csvText.error().message;

    DB::CsvDocument source(sampleHints());
    ASSERT_TRUE(source.readFromText(*csvText).has_value());

    DB::JsonDocument json;
    auto copied = json.readFrom(source);
    ASSERT_TRUE(copied.has_value()) << copied.error().message;
    EXPECT_EQ(asMaps(json.records()), asMaps(sample()));

    DB::CsvDocument back(sampleHints());
    ASSERT_TRUE(json.writeTo(back).has_value());
    EXPECT_EQ(asMaps(back.records()), asMaps(sample()));
}

TEST(DbJsonDocument, JsonKeepsIntegerTypeThatCsvReadsAsText) {
    // Without hints CSV reads "7" as text; the copy into JSON carries that text as a JSON string,
    // which is the documented behaviour of a copy: the records are copied, not re-typed.
    DB::CsvDocument csv;  // no hints
    ASSERT_TRUE(csv.readFromText("id\n7\n").has_value());

    DB::JsonDocument json;
    ASSERT_TRUE(json.readFrom(csv).has_value());
    ASSERT_EQ(json.records().size(), 1u);
    EXPECT_EQ(json.records()[0].get<std::string>("id").value(), "7");
}

TEST(DbJsonDocument, JsonToCsvWritesTheValuesAsCellText) {
    DB::JsonDocument json;
    ASSERT_TRUE(json.readFromText(R"([{"id":3,"score":0.5,"note":null}])").has_value());

    DB::CsvDocument csv;
    ASSERT_TRUE(json.writeTo(csv).has_value());
    auto text = csv.writeToText();
    ASSERT_TRUE(text.has_value()) << text.error().message;
    EXPECT_NE(text->find("3,"), std::string::npos) << *text;
    EXPECT_NE(text->find("0.5"), std::string::npos) << *text;
}

TEST(DbJsonDocument, ReadFromSelfIsANoOpCopy) {
    DB::JsonDocument document;
    document.setRecords(sample());
    ASSERT_TRUE(document.readFrom(document).has_value());
    EXPECT_EQ(asMaps(document.records()), asMaps(sample()));
}
