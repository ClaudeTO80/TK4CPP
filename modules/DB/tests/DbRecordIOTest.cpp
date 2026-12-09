/**
 * @file DbRecordIOTest.cpp
 * @brief GoogleTest suite for RecordIO: database transfer of records.
 * @details CSV, JSON and XML documents are tested in their own suites. Database tests use a private
 *          in-memory SQLite database.
 */
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "TK4CPP/DB/DB.h"
#include "TK4CPP/DB/Features.h"
#if TK4CPP_DB_HAS_CSV
#include "TK4CPP/DB/Formats/CsvDocument.h"
#endif
#include "TK4CPP/DB/RecordIO.h"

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

#if TK4CPP_DB_HAS_CSV
/** @brief Hints that make the sample read back with its own types. */
DB::ImportOptions sampleHints() {
    DB::ImportOptions options;
    options.types = {{"id", DB::ColumnType::Integer}, {"score", DB::ColumnType::Real}};
    return options;
}

#endif

DB::ConnectionSettings memorySettings() {
    return {"sqlite3", "db=:memory:"};
}

/** @brief Opens a fresh in-memory database; the test fails if it cannot be opened. */
std::unique_ptr<DB::IConnection> openMemory() {
    auto conn = DB::connect(memorySettings());
    EXPECT_TRUE(conn.has_value()) << (conn.has_value() ? "" : conn.error().message);
    return conn.has_value() ? std::move(*conn) : nullptr;
}

#if TK4CPP_DB_HAS_CSV
/** @brief A unique empty directory for a test's files. */
std::filesystem::path freshDirectory() {
    const auto path = std::filesystem::temp_directory_path() /
                      ("tk4cpp_recordio_" + std::to_string(std::random_device{}()));
    std::filesystem::create_directories(path);
    return path;
}

#endif

} // namespace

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

#if TK4CPP_DB_HAS_CSV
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

    // The rows go to a CSV document, which writes them to a file.
    DB::CsvDocument out;
    out.setRecords(*exported);
    const auto path = dir / "source.csv";
    ASSERT_TRUE(out.writeToFile(path).has_value());

    DB::CsvDocument in(sampleHints());
    auto loaded = in.readFromFile(path);
    ASSERT_TRUE(loaded.has_value()) << loaded.error().message;
    ASSERT_TRUE(DB::insertRecords(*conn, DB::Table("target"), in.records()).has_value());

    auto copied = DB::selectRecords(*conn, DB::Table("target").select().orderBy(DB::Table("target").column("id")));
    ASSERT_TRUE(copied.has_value()) << copied.error().message;
    EXPECT_EQ(asMaps(*copied), asMaps(sample()));

    std::filesystem::remove_all(dir);
}

#endif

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
