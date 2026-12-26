/**
 * @file DbCsvDocumentTest.cpp
 * @brief GoogleTest suite for CsvDocument: text and file round trips, type hints, errors, and encoding.
 */
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <random>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "TK4CPP/CSV/Table.h"
#include "TK4CPP/DB/Formats/CsvDocument.h"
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

/** @brief Hints that make the sample read back with its own types. */
DB::ImportOptions sampleHints() {
    DB::ImportOptions options;
    options.types = {{"id", DB::ColumnType::Integer}, {"score", DB::ColumnType::Real}};
    return options;
}

/** @brief A fresh directory for a test's files, removed by the caller. */
std::filesystem::path freshDirectory() {
    const auto path = std::filesystem::temp_directory_path() /
                      ("tk4cpp_csvdoc_" + std::to_string(std::random_device{}()));
    std::filesystem::create_directories(path);
    return path;
}

} // namespace

TEST(DbCsvDocument, FormatNameIsCsv) {
    EXPECT_EQ(DB::CsvDocument{}.formatName(), "csv");
}

TEST(DbCsvDocument, TextRoundTripKeepsValuesQuotesAndNulls) {
    DB::CsvDocument writer(sampleHints());
    writer.setRecords(sample());
    auto text = writer.writeToText();
    ASSERT_TRUE(text.has_value()) << text.error().message;

    DB::CsvDocument reader(sampleHints());
    auto read = reader.readFromText(*text);
    ASSERT_TRUE(read.has_value()) << read.error().message;
    EXPECT_EQ(asMaps(reader.records()), asMaps(sample()));
}

TEST(DbCsvDocument, FileRoundTripKeepsValuesQuotesAndNulls) {
    const auto dir = freshDirectory();
    const auto path = dir / "people.csv";

    DB::CsvDocument writer(sampleHints());
    writer.setRecords(sample());
    ASSERT_TRUE(writer.writeToFile(path).has_value());

    DB::CsvDocument reader(sampleHints());
    auto read = reader.readFromFile(path);
    ASSERT_TRUE(read.has_value()) << read.error().message;
    EXPECT_EQ(asMaps(reader.records()), asMaps(sample()));

    std::filesystem::remove_all(dir);
}

TEST(DbCsvDocument, MissingFileIsIoError) {
    DB::CsvDocument document;
    auto read = document.readFromFile("/nonexistent-tk4cpp-csvdoc/none.csv");
    ASSERT_FALSE(read.has_value());
    EXPECT_EQ(read.error().code, DB::ErrorCode::IoError);
}

TEST(DbCsvDocument, TypedCellThatDoesNotFitIsConversionErrorWithPosition) {
    DB::ImportOptions options;
    options.types = {{"id", DB::ColumnType::Integer}};
    DB::CsvDocument document(options);
    auto result = document.readFromText("id,name\n1,a\nx,b\n");
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, DB::ErrorCode::ConversionError);
    EXPECT_NE(result.error().message.find("row 2"), std::string::npos) << result.error().message;
    EXPECT_NE(result.error().message.find("column 'id'"), std::string::npos) << result.error().message;
    EXPECT_TRUE(document.records().empty()) << "a failed read must keep the records unchanged";
}

TEST(DbCsvDocument, HintForAColumnNotInTheInputIsInvalidArgument) {
    DB::ImportOptions options;
    options.types = {{"idd", DB::ColumnType::Integer}};  // misspelt on purpose
    DB::CsvDocument document(options);
    auto result = document.readFromText("id\n1\n");
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, DB::ErrorCode::InvalidArgument);
}

TEST(DbCsvDocument, WithoutHeaderIsFormatError) {
    CSV::ParseOptions parse;
    parse.hasHeader = false;
    DB::CsvDocument document({}, parse);
    auto result = document.readFromText("a,b\n1,2\n");
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, DB::ErrorCode::FormatError);
}

TEST(DbCsvDocument, RowWiderThanHeaderIsFormatError) {
    DB::CsvDocument document;
    auto result = document.readFromText("a,b\n1,2,3\n");
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, DB::ErrorCode::FormatError);
}

TEST(DbCsvDocument, ShorterRowGetsNullForMissingCells) {
    DB::CsvDocument document;
    ASSERT_TRUE(document.readFromText("a,b\n1\n").has_value());
    ASSERT_EQ(document.records().size(), 1u);
    auto b = document.records()[0].get<std::optional<std::string>>("b");
    ASSERT_TRUE(b.has_value()) << "the header column must exist in every record";
    EXPECT_FALSE(b->has_value());
}

TEST(DbCsvDocument, BooleanHintAndEmptyTextKeptWhenEmptyAsNullIsOff) {
    DB::ImportOptions options;
    options.types = {{"flag", DB::ColumnType::Boolean}};
    options.emptyAsNull = false;
    DB::CsvDocument document(options);
    auto result = document.readFromText("flag,t\ntrue,\nFALSE,x\n");
    ASSERT_TRUE(result.has_value()) << result.error().message;
    EXPECT_EQ(document.records()[0].get<std::int64_t>("flag").value(), 1);
    EXPECT_EQ(document.records()[1].get<std::int64_t>("flag").value(), 0);
    EXPECT_EQ(document.records()[0].get<std::string>("t").value(), "");
}

TEST(DbCsvDocument, Windows1252FileIsWrittenAndReadBackAsUtf8) {
    const auto dir = freshDirectory();
    const auto path = dir / "latin.csv";
    CSV::ParseOptions parse;
    parse.encoding = CSV::TextEncoding::Windows1252;

    DB::Record record;
    record.set("city", std::string("caf\xc3\xa9"));  // "café" in UTF-8
    DB::CsvDocument writer({}, parse);
    writer.setRecords({record});
    ASSERT_TRUE(writer.writeToFile(path).has_value());

    // On disk the é is the single Windows-1252 byte 0xE9.
    std::string bytes;
    {
        // The stream is closed before the directory is removed: Windows will not delete an open file.
        std::ifstream raw(path, std::ios::binary);
        bytes.assign(std::istreambuf_iterator<char>(raw), std::istreambuf_iterator<char>());
    }
    EXPECT_NE(bytes.find('\xe9'), std::string::npos);

    DB::CsvDocument reader({}, parse);
    ASSERT_TRUE(reader.readFromFile(path).has_value());
    EXPECT_EQ(reader.records()[0].get<std::string>("city").value(), "caf\xc3\xa9");

    std::filesystem::remove_all(dir);
}

TEST(DbCsvDocument, RecordsWithoutColumnsCannotBeWritten) {
    DB::CsvDocument document;
    document.setRecords({DB::Record{}});
    auto text = document.writeToText();
    ASSERT_FALSE(text.has_value());
    EXPECT_EQ(text.error().code, DB::ErrorCode::InvalidArgument);
}

TEST(DbCsvDocument, NoRecordsWriteAnEmptyText) {
    DB::CsvDocument document;
    auto text = document.writeToText();
    ASSERT_TRUE(text.has_value()) << text.error().message;
    EXPECT_TRUE(text->empty());
}
