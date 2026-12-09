/**
 * @file DbXmlDocumentTest.cpp
 * @brief GoogleTest suite for XmlDocument: text and file round trips, type hints, errors, element names, and
 *        copies between CSV, JSON and XML documents.
 * @details Built only with TK4CPP_XML_BACKEND=LIBXML2 (see tests/CMakeLists.txt).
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
#include "TK4CPP/DB/Formats/XmlDocument.h"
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
                      ("tk4cpp_xmldoc_" + std::to_string(std::random_device{}()));
    std::filesystem::create_directories(path);
    return path;
}

} // namespace

TEST(DbXmlDocument, FormatNameIsXml) {
    EXPECT_EQ(DB::XmlDocument{}.formatName(), "xml");
}

TEST(DbXmlDocument, DefaultNamesAreRecordsAndRecord) {
    DB::XmlDocument document;
    EXPECT_EQ(document.rootName(), "records");
    EXPECT_EQ(document.rowName(), "record");
}

TEST(DbXmlDocument, TextRoundTripKeepsValuesAndNulls) {
    DB::XmlDocument writer(sampleHints(), "people", "person");
    writer.setRecords(sample());
    auto text = writer.writeToText();
    ASSERT_TRUE(text.has_value()) << text.error().message;

    DB::XmlDocument reader(sampleHints(), "people", "person");
    auto read = reader.readFromText(*text);
    ASSERT_TRUE(read.has_value()) << read.error().message;
    EXPECT_EQ(asMaps(reader.records()), asMaps(sample()));
}

TEST(DbXmlDocument, RootAndRowNamesAreWritten) {
    DB::XmlDocument writer(sampleHints(), "people", "person");
    writer.setRecords(sample());
    auto text = writer.writeToText();
    ASSERT_TRUE(text.has_value()) << text.error().message;
    EXPECT_NE(text->find("<people>"), std::string::npos) << *text;
    EXPECT_NE(text->find("<person>"), std::string::npos) << *text;
}

TEST(DbXmlDocument, FileRoundTripKeepsValuesAndNulls) {
    const auto dir = freshDirectory();
    const auto path = dir / "people.xml";

    DB::XmlDocument writer(sampleHints(), "people", "person");
    writer.setRecords(sample());
    ASSERT_TRUE(writer.writeToFile(path).has_value());

    DB::XmlDocument reader(sampleHints(), "people", "person");
    auto read = reader.readFromFile(path);
    ASSERT_TRUE(read.has_value()) << read.error().message;
    EXPECT_EQ(asMaps(reader.records()), asMaps(sample()));

    std::filesystem::remove_all(dir);
}

TEST(DbXmlDocument, MissingFileIsIoError) {
    DB::XmlDocument document;
    auto read = document.readFromFile("/nonexistent-tk4cpp-xmldoc/none.xml");
    ASSERT_FALSE(read.has_value());
    EXPECT_EQ(read.error().code, DB::ErrorCode::IoError);
}

TEST(DbXmlDocument, MalformedTextIsFormatErrorAndKeepsRecords) {
    DB::XmlDocument document;
    document.setRecords(sample());
    auto result = document.readFromText("not xml at all");
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, DB::ErrorCode::FormatError);
    EXPECT_EQ(asMaps(document.records()), asMaps(sample())) << "a failed read must keep the records unchanged";
}

TEST(DbXmlDocument, RepeatedColumnInOneRowIsFormatError) {
    DB::XmlDocument document;
    auto result = document.readFromText("<r><row><a>1</a><a>2</a></row></r>");
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, DB::ErrorCode::FormatError);
}

TEST(DbXmlDocument, NestedElementInsideColumnIsFormatError) {
    DB::XmlDocument document;
    auto result = document.readFromText("<r><row><a><b>1</b></a></row></r>");
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, DB::ErrorCode::FormatError);
}

TEST(DbXmlDocument, TypedCellThatDoesNotFitIsConversionError) {
    DB::ImportOptions options;
    options.types = {{"id", DB::ColumnType::Integer}};
    DB::XmlDocument document(options);
    auto result = document.readFromText("<r><row><id>1</id></row><row><id>x</id></row></r>");
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, DB::ErrorCode::ConversionError);
    EXPECT_NE(result.error().message.find("record 2"), std::string::npos) << result.error().message;
}

TEST(DbXmlDocument, HintForAColumnNotInTheInputIsInvalidArgument) {
    DB::ImportOptions options;
    options.types = {{"idd", DB::ColumnType::Integer}};  // misspelt on purpose
    DB::XmlDocument document(options);
    auto result = document.readFromText("<r><row><id>1</id></row></r>");
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, DB::ErrorCode::InvalidArgument);
}

TEST(DbXmlDocument, ColumnNameThatIsNotAnXmlNameIsFormatError) {
    DB::Record record;
    record.set("1bad", std::int64_t{1});
    DB::XmlDocument document;
    document.setRecords({record});
    auto text = document.writeToText();
    ASSERT_FALSE(text.has_value());
    EXPECT_EQ(text.error().code, DB::ErrorCode::FormatError);
}

TEST(DbXmlDocument, InvalidRootNameIsFormatError) {
    DB::XmlDocument document({}, "1bad root", "record");
    document.setRecords(sample());
    auto text = document.writeToText();
    ASSERT_FALSE(text.has_value());
    EXPECT_EQ(text.error().code, DB::ErrorCode::FormatError);
}

TEST(DbXmlDocument, BlobHasNoXmlFormAndIsConversionError) {
    DB::Record record;
    record.set("blob", DB::Blob{std::byte{1}, std::byte{2}});
    DB::XmlDocument document;
    document.setRecords({record});
    auto text = document.writeToText();
    ASSERT_FALSE(text.has_value());
    EXPECT_EQ(text.error().code, DB::ErrorCode::ConversionError);
}

TEST(DbXmlDocument, NonFiniteRealIsConversionError) {
    DB::Record record;
    record.set("x", std::numeric_limits<double>::infinity());
    DB::XmlDocument document;
    document.setRecords({record});
    auto text = document.writeToText();
    ASSERT_FALSE(text.has_value());
    EXPECT_EQ(text.error().code, DB::ErrorCode::ConversionError);
}

TEST(DbXmlDocument, EmptyElementIsNullUnlessEmptyAsNullIsOff) {
    DB::XmlDocument asNull;
    ASSERT_TRUE(asNull.readFromText("<r><row><a></a></row></r>").has_value());
    EXPECT_FALSE(asNull.records()[0].get<std::optional<std::string>>("a")->has_value());

    DB::ImportOptions keepEmpty;
    keepEmpty.emptyAsNull = false;
    DB::XmlDocument kept(keepEmpty);
    auto read = kept.readFromText("<r><row><a></a></row></r>");
    ASSERT_TRUE(read.has_value()) << read.error().message;
    EXPECT_EQ(kept.records()[0].get<std::string>("a").value(), "");
}

TEST(DbXmlDocument, EmptyDocumentRoundTrips) {
    DB::XmlDocument writer;
    auto text = writer.writeToText();
    ASSERT_TRUE(text.has_value()) << text.error().message;

    DB::XmlDocument reader;
    ASSERT_TRUE(reader.readFromText(*text).has_value());
    EXPECT_TRUE(reader.records().empty());
}

TEST(DbXmlDocument, CsvToXmlAndBackKeepsEveryRecord) {
    DB::CsvDocument csv(sampleHints());
    csv.setRecords(sample());

    DB::XmlDocument xml(sampleHints(), "people", "person");
    ASSERT_TRUE(xml.readFrom(csv).has_value());
    EXPECT_EQ(asMaps(xml.records()), asMaps(sample()));

    DB::CsvDocument back(sampleHints());
    ASSERT_TRUE(xml.writeTo(back).has_value());
    EXPECT_EQ(asMaps(back.records()), asMaps(sample()));
}

TEST(DbXmlDocument, JsonToXmlThenHintedReadKeepsIntegers) {
    // JSON keeps the integer type; XML carries text, so the integer comes back only with a hint.
    DB::JsonDocument json;
    ASSERT_TRUE(json.readFromText(R"([{"id":7,"name":"x"}])").has_value());

    DB::XmlDocument xml(DB::ImportOptions{}, "people", "person");
    ASSERT_TRUE(json.writeTo(xml).has_value());
    auto text = xml.writeToText();
    ASSERT_TRUE(text.has_value()) << text.error().message;
    EXPECT_NE(text->find("<id>7</id>"), std::string::npos) << *text;

    DB::ImportOptions hints;
    hints.types = {{"id", DB::ColumnType::Integer}};
    DB::XmlDocument reader(hints);
    ASSERT_TRUE(reader.readFromText(*text).has_value());
    EXPECT_EQ(reader.records()[0].get<std::int64_t>("id").value(), 7);
}

TEST(DbXmlDocument, ReadFromSelfIsANoOpCopy) {
    DB::XmlDocument document(sampleHints());
    document.setRecords(sample());
    ASSERT_TRUE(document.readFrom(document).has_value());
    EXPECT_EQ(asMaps(document.records()), asMaps(sample()));
}
