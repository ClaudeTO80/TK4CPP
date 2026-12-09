/**
 * @file DbRecordIOTest.cpp
 * @brief GoogleTest suite for RecordIO: CSV, JSON and XML conversions, file helpers and database transfer.
 * @details Database tests use a private in-memory SQLite database; file tests use a fresh directory under
 *          the system temporary folder, removed at the end of each test.
 */
#include <cstddef>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "TK4CPP/CSV/Table.h"
#include "TK4CPP/DB/DB.h"
#include "TK4CPP/DB/RecordIO.h"
#include "TK4CPP/JSON/Json.h"
#include "TK4CPP/XML/XmlLibxml2.h"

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

DB::ConnectionSettings memorySettings() {
    return {"sqlite3", "db=:memory:"};
}

/** @brief Opens a fresh in-memory database; the test fails if it cannot be opened. */
std::unique_ptr<DB::IConnection> openMemory() {
    auto conn = DB::connect(memorySettings());
    EXPECT_TRUE(conn.has_value()) << (conn.has_value() ? "" : conn.error().message);
    return conn.has_value() ? std::move(*conn) : nullptr;
}

/** @brief A unique empty directory for a test's files. */
std::filesystem::path freshDirectory() {
    const auto path = std::filesystem::temp_directory_path() /
                      ("tk4cpp_recordio_" + std::to_string(std::random_device{}()));
    std::filesystem::create_directories(path);
    return path;
}

} // namespace

// ---------------------------------------------------------------- CSV

TEST(DbRecordIOCsv, RoundTripKeepsValuesQuotesAndNulls) {
    auto table = DB::recordsToCsv(sample());
    ASSERT_TRUE(table.has_value()) << table.error().message;
    auto text = table->toString();
    ASSERT_TRUE(text.has_value()) << text.error().message;

    auto parsed = CSV::Table::parse(*text);
    ASSERT_TRUE(parsed.has_value()) << parsed.error().message;
    auto back = DB::recordsFromCsv(*parsed, sampleHints());
    ASSERT_TRUE(back.has_value()) << back.error().message;
    EXPECT_EQ(asMaps(*back), asMaps(sample()));
}

TEST(DbRecordIOCsv, TypedCellThatDoesNotFitIsConversionErrorWithPosition) {
    auto parsed = CSV::Table::parse("id,name\n1,a\nx,b\n");
    ASSERT_TRUE(parsed.has_value());
    DB::ImportOptions options;
    options.types = {{"id", DB::ColumnType::Integer}};
    auto result = DB::recordsFromCsv(*parsed, options);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, DB::ErrorCode::ConversionError);
    EXPECT_NE(result.error().message.find("row 2"), std::string::npos) << result.error().message;
    EXPECT_NE(result.error().message.find("column 'id'"), std::string::npos) << result.error().message;
}

TEST(DbRecordIOCsv, HintForAColumnNotInTheInputIsInvalidArgument) {
    auto parsed = CSV::Table::parse("id\n1\n");
    ASSERT_TRUE(parsed.has_value());
    DB::ImportOptions options;
    options.types = {{"idd", DB::ColumnType::Integer}};  // misspelt on purpose
    auto result = DB::recordsFromCsv(*parsed, options);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, DB::ErrorCode::InvalidArgument);
}

TEST(DbRecordIOCsv, WithoutHeaderIsFormatError) {
    CSV::ParseOptions options;
    options.hasHeader = false;
    auto parsed = CSV::Table::parse("a,b\n1,2\n", options);
    ASSERT_TRUE(parsed.has_value());
    auto result = DB::recordsFromCsv(*parsed);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, DB::ErrorCode::FormatError);
}

TEST(DbRecordIOCsv, RowWiderThanHeaderIsFormatError) {
    auto parsed = CSV::Table::parse("a,b\n1,2,3\n");
    ASSERT_TRUE(parsed.has_value());
    auto result = DB::recordsFromCsv(*parsed);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, DB::ErrorCode::FormatError);
}

TEST(DbRecordIOCsv, ShorterRowGetsNullForMissingCells) {
    auto parsed = CSV::Table::parse("a,b\n1\n");
    ASSERT_TRUE(parsed.has_value());
    auto result = DB::recordsFromCsv(*parsed);
    ASSERT_TRUE(result.has_value()) << result.error().message;
    ASSERT_EQ(result->size(), 1u);
    auto b = (*result)[0].get<std::optional<std::string>>("b");
    ASSERT_TRUE(b.has_value());
    EXPECT_FALSE(b->has_value());
}

TEST(DbRecordIOCsv, BooleanHintAndEmptyTextKeptWhenEmptyAsNullIsOff) {
    auto parsed = CSV::Table::parse("flag,t\ntrue,\nFALSE,x\n");
    ASSERT_TRUE(parsed.has_value());
    DB::ImportOptions options;
    options.types = {{"flag", DB::ColumnType::Boolean}};
    options.emptyAsNull = false;
    auto result = DB::recordsFromCsv(*parsed, options);
    ASSERT_TRUE(result.has_value()) << result.error().message;
    EXPECT_EQ((*result)[0].get<std::int64_t>("flag").value(), 1);
    EXPECT_EQ((*result)[1].get<std::int64_t>("flag").value(), 0);
    EXPECT_EQ((*result)[0].get<std::string>("t").value(), "");
}

// ---------------------------------------------------------------- JSON

TEST(DbRecordIOJson, RoundTripKeepsTypesAndNulls) {
    auto document = DB::recordsToJson(sample());
    ASSERT_TRUE(document.has_value()) << document.error().message;
    auto text = JSON::serialize(*document);

    auto parsed = JSON::parse(text);
    ASSERT_TRUE(parsed.has_value()) << parsed.error().message;
    auto back = DB::recordsFromJson(*parsed);
    ASSERT_TRUE(back.has_value()) << back.error().message;
    EXPECT_EQ(asMaps(*back), asMaps(sample()));
}

TEST(DbRecordIOJson, NotAnArrayIsFormatError) {
    auto parsed = JSON::parse("{}");
    ASSERT_TRUE(parsed.has_value());
    auto result = DB::recordsFromJson(*parsed);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, DB::ErrorCode::FormatError);
}

TEST(DbRecordIOJson, ElementThatIsNotAnObjectIsFormatError) {
    auto parsed = JSON::parse("[1]");
    ASSERT_TRUE(parsed.has_value());
    auto result = DB::recordsFromJson(*parsed);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, DB::ErrorCode::FormatError);
}

TEST(DbRecordIOJson, NestedMemberIsFormatError) {
    auto parsed = JSON::parse(R"([{"a":[1]}])");
    ASSERT_TRUE(parsed.has_value());
    auto result = DB::recordsFromJson(*parsed);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, DB::ErrorCode::FormatError);
}

TEST(DbRecordIOJson, BlobHasNoJsonForm) {
    DB::Record record;
    record.set("blob", DB::Blob{std::byte{1}, std::byte{2}});
    auto result = DB::recordsToJson({record});
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, DB::ErrorCode::ConversionError);
}

// ---------------------------------------------------------------- XML

TEST(DbRecordIOXml, RoundTripKeepsTypesAndNulls) {
    auto document = DB::recordsToXml(sample(), "people", "person");
    ASSERT_TRUE(document.has_value()) << document.error().message;
    const std::string text = (*document)->saveToString();

    auto parsed = XML::LibXml2Document::create();
    ASSERT_TRUE(parsed->loadFromString(text));
    auto back = DB::recordsFromXml(*parsed, sampleHints());
    ASSERT_TRUE(back.has_value()) << back.error().message;
    EXPECT_EQ(asMaps(*back), asMaps(sample()));
}

TEST(DbRecordIOXml, MalformedTextHasNoRootAndIsFormatError) {
    auto parsed = XML::LibXml2Document::create();
    (void)parsed->loadFromString("not xml at all");
    auto result = DB::recordsFromXml(*parsed);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, DB::ErrorCode::FormatError);
}

TEST(DbRecordIOXml, RepeatedColumnInOneRowIsFormatError) {
    auto parsed = XML::LibXml2Document::create();
    ASSERT_TRUE(parsed->loadFromString("<r><row><a>1</a><a>2</a></row></r>"));
    auto result = DB::recordsFromXml(*parsed);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, DB::ErrorCode::FormatError);
}

TEST(DbRecordIOXml, NestedElementInsideColumnIsFormatError) {
    auto parsed = XML::LibXml2Document::create();
    ASSERT_TRUE(parsed->loadFromString("<r><row><a><b>1</b></a></row></r>"));
    auto result = DB::recordsFromXml(*parsed);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, DB::ErrorCode::FormatError);
}

TEST(DbRecordIOXml, ColumnNameThatIsNotAnXmlNameIsFormatError) {
    DB::Record record;
    record.set("1bad", std::int64_t{1});
    auto result = DB::recordsToXml({record});
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, DB::ErrorCode::FormatError);
}

TEST(DbRecordIOXml, EmptyElementIsNullUnlessEmptyAsNullIsOff) {
    auto parsed = XML::LibXml2Document::create();
    ASSERT_TRUE(parsed->loadFromString("<r><row><a></a></row></r>"));

    auto asNull = DB::recordsFromXml(*parsed);
    ASSERT_TRUE(asNull.has_value()) << asNull.error().message;
    EXPECT_FALSE((*asNull)[0].get<std::optional<std::string>>("a")->has_value());

    DB::ImportOptions keepEmpty;
    keepEmpty.emptyAsNull = false;
    auto kept = DB::recordsFromXml(*parsed, keepEmpty);
    ASSERT_TRUE(kept.has_value()) << kept.error().message;
    EXPECT_EQ((*kept)[0].get<std::string>("a").value(), "");
}

// ---------------------------------------------------------------- files

TEST(DbRecordIOFiles, CsvJsonAndXmlFilesRoundTrip) {
    const auto dir = freshDirectory();
    const auto csvPath = dir / "people.csv";
    const auto jsonPath = dir / "people.json";
    const auto xmlPath = dir / "people.xml";

    ASSERT_TRUE(DB::saveCsvFile(sample(), csvPath).has_value());
    ASSERT_TRUE(DB::saveJsonFile(sample(), jsonPath).has_value());
    ASSERT_TRUE(DB::saveXmlFile(sample(), xmlPath, "people", "person").has_value());

    auto fromCsv = DB::loadCsvFile(csvPath, sampleHints());
    ASSERT_TRUE(fromCsv.has_value()) << fromCsv.error().message;
    EXPECT_EQ(asMaps(*fromCsv), asMaps(sample()));

    auto fromJson = DB::loadJsonFile(jsonPath);
    ASSERT_TRUE(fromJson.has_value()) << fromJson.error().message;
    EXPECT_EQ(asMaps(*fromJson), asMaps(sample()));

    auto fromXml = DB::loadXmlFile(xmlPath, sampleHints());
    ASSERT_TRUE(fromXml.has_value()) << fromXml.error().message;
    EXPECT_EQ(asMaps(*fromXml), asMaps(sample()));

    std::filesystem::remove_all(dir);
}

TEST(DbRecordIOFiles, MissingFilesAreIoErrors) {
    const auto missing = std::filesystem::path("/nonexistent-tk4cpp-recordio/none.ext");
    EXPECT_EQ(DB::loadCsvFile(missing).error().code, DB::ErrorCode::IoError);
    EXPECT_EQ(DB::loadJsonFile(missing).error().code, DB::ErrorCode::IoError);
    EXPECT_EQ(DB::loadXmlFile(missing).error().code, DB::ErrorCode::IoError);
}

// ---------------------------------------------------------------- database

TEST(DbRecordIODatabase, InsertThenSelectReturnsTheSameRecords) {
    auto conn = openMemory();
    ASSERT_NE(conn, nullptr);
    ASSERT_TRUE(conn->execute("CREATE TABLE people (id INTEGER PRIMARY KEY, name TEXT, score REAL, note TEXT)")
                    .has_value());

    const DB::Table people("people");
    auto inserted = DB::insertRecords(*conn, people, sample());
    ASSERT_TRUE(inserted.has_value()) << inserted.error().message;
    EXPECT_EQ(*inserted, 2u);

    auto selected = DB::selectRecords(*conn, people.select().orderBy(people.column("id")));
    ASSERT_TRUE(selected.has_value()) << selected.error().message;
    EXPECT_EQ(asMaps(*selected), asMaps(sample()));
}

TEST(DbRecordIODatabase, FailedBatchIsRolledBackCompletely) {
    auto conn = openMemory();
    ASSERT_NE(conn, nullptr);
    ASSERT_TRUE(conn->execute("CREATE TABLE ids (id INTEGER PRIMARY KEY)").has_value());

    DB::Record one;
    one.set("id", std::int64_t{1});
    DB::Record two;
    two.set("id", std::int64_t{2});
    const DB::Table ids("ids");
    auto result = DB::insertRecords(*conn, ids, {one, two, one});  // the third row repeats the key
    ASSERT_FALSE(result.has_value());

    auto remaining = DB::selectRecords(*conn, ids.select());
    ASSERT_TRUE(remaining.has_value());
    EXPECT_TRUE(remaining->empty()) << "rows of a failed batch must not be kept";
}

TEST(DbRecordIODatabase, EmptyListInsertsNothing) {
    auto conn = openMemory();
    ASSERT_NE(conn, nullptr);
    auto inserted = DB::insertRecords(*conn, DB::Table("does_not_exist"), {});
    ASSERT_TRUE(inserted.has_value());
    EXPECT_EQ(*inserted, 0u);
}

TEST(DbRecordIODatabase, TableToCsvFileAndBackToAnotherTable) {
    const auto dir = freshDirectory();
    auto conn = openMemory();
    ASSERT_NE(conn, nullptr);
    const std::string schema = "(id INTEGER PRIMARY KEY, name TEXT, score REAL, note TEXT)";
    ASSERT_TRUE(conn->execute("CREATE TABLE source " + schema).has_value());
    ASSERT_TRUE(conn->execute("CREATE TABLE target " + schema).has_value());

    ASSERT_TRUE(DB::insertRecords(*conn, DB::Table("source"), sample()).has_value());
    auto exported = DB::selectRecords(*conn, DB::Table("source").select());
    ASSERT_TRUE(exported.has_value()) << exported.error().message;
    const auto path = dir / "source.csv";
    ASSERT_TRUE(DB::saveCsvFile(*exported, path).has_value());

    auto loaded = DB::loadCsvFile(path, sampleHints());
    ASSERT_TRUE(loaded.has_value()) << loaded.error().message;
    ASSERT_TRUE(DB::insertRecords(*conn, DB::Table("target"), *loaded).has_value());

    auto copied = DB::selectRecords(*conn, DB::Table("target").select().orderBy(DB::Table("target").column("id")));
    ASSERT_TRUE(copied.has_value()) << copied.error().message;
    EXPECT_EQ(asMaps(*copied), asMaps(sample()));

    std::filesystem::remove_all(dir);
}

TEST(DbRecordIODatabase, HostileColumnNamesFromAFileAreQuotedNotExecuted) {
    auto conn = openMemory();
    ASSERT_NE(conn, nullptr);
    // A quote inside the name, and a name that would end the statement if it were not quoted.
    const std::string quoteName = "we\"ird";
    const std::string hostileName = "x) VALUES (1); DROP TABLE victim; --";
    ASSERT_TRUE(conn->execute("CREATE TABLE victim (id INTEGER)").has_value());
    ASSERT_TRUE(conn->execute("CREATE TABLE odd (\"we\"\"ird\" TEXT, \"x) VALUES (1); DROP TABLE victim; --\" TEXT)")
                    .has_value());

    DB::Record record;
    record.set(quoteName, std::string("quoted"));
    record.set(hostileName, std::string("kept"));
    auto inserted = DB::insertRecords(*conn, DB::Table("odd"), {record});
    ASSERT_TRUE(inserted.has_value()) << inserted.error().message;

    auto rows = DB::selectRecords(*conn, DB::Table("odd").select());
    ASSERT_TRUE(rows.has_value()) << rows.error().message;
    ASSERT_EQ(rows->size(), 1u);
    EXPECT_EQ((*rows)[0].get<std::string>(quoteName).value(), "quoted");
    EXPECT_EQ((*rows)[0].get<std::string>(hostileName).value(), "kept");

    // The table named in the hostile name was not dropped by the statement.
    EXPECT_TRUE(DB::selectRecords(*conn, DB::Table("victim").select()).has_value());
}
