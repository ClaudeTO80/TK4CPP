/**
 * @file DbRecordDocumentTest.cpp
 * @brief GoogleTest suite for the RecordDocument base class, using two small test-only formats.
 * @details The formats here are plain text, one record per line, so the base class is tested without
 *          the CSV, JSON or XML modules.
 */
#include <cstddef>
#include <expected>
#include <filesystem>
#include <fstream>
#include <memory>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "TK4CPP/DB/RecordDocument.h"

using namespace TK4CPP;

namespace {

/**
 * @brief One record per line, in a column named by the format. A line "BAD" makes parse() fail.
 */
class LinesDocument : public DB::RecordDocument {
public:
    explicit LinesDocument(std::string column) : column_(std::move(column)) {}

    [[nodiscard]] std::string_view formatName() const noexcept override { return "lines"; }

protected:
    [[nodiscard]] DB::Result<std::vector<DB::Record>> parse(std::string_view text) const override {
        std::vector<DB::Record> out;
        std::size_t start = 0;
        while (start < text.size()) {
            std::size_t end = text.find('\n', start);
            if (end == std::string_view::npos) {
                end = text.size();
            }
            const std::string_view line = text.substr(start, end - start);
            if (line == "BAD") {
                return std::unexpected(DB::Error{DB::ErrorCode::FormatError, "line BAD is not accepted"});
            }
            DB::Record record;
            record.set(column_, std::string(line));
            out.push_back(std::move(record));
            start = end + 1;
        }
        return out;
    }

    [[nodiscard]] DB::Result<std::string> serialize(const std::vector<DB::Record>& records) const override {
        std::string text;
        for (const DB::Record& record : records) {
            auto value = record.get<std::string>(column_);
            if (!value) {
                return std::unexpected(DB::Error{DB::ErrorCode::ConversionError, "a record has no " + column_});
            }
            text += *value;
            text += '\n';
        }
        return text;
    }

private:
    std::string column_;
};

/** @brief The values of one text column, in order. */
std::vector<std::string> texts(const std::vector<DB::Record>& records, const std::string& column) {
    std::vector<std::string> out;
    for (const DB::Record& record : records) {
        out.push_back(record.get<std::string>(column).value());
    }
    return out;
}

/** @brief A fresh directory for a test's files, removed by the caller. */
std::filesystem::path freshDirectory() {
    const auto path = std::filesystem::temp_directory_path() /
                      ("tk4cpp_recorddoc_" + std::to_string(std::random_device{}()));
    std::filesystem::create_directories(path);
    return path;
}

/** @brief A document holding one record with the given text in column "line". */
LinesDocument withOneLine(const std::string& text) {
    LinesDocument document("line");
    DB::Record record;
    record.set("line", text);
    document.setRecords({record});
    return document;
}

} // namespace

TEST(DbRecordDocument, ReadFromFileParsesAndWriteToFileSerializes) {
    const auto dir = freshDirectory();
    const auto path = dir / "lines.txt";
    LinesDocument source("line");
    DB::Record first;
    first.set("line", std::string("alpha"));
    DB::Record second;
    second.set("line", std::string("beta"));
    source.setRecords({first, second});
    ASSERT_TRUE(source.writeToFile(path).has_value());

    LinesDocument target("line");
    auto read = target.readFromFile(path);
    ASSERT_TRUE(read.has_value()) << read.error().message;
    EXPECT_EQ(texts(target.records(), "line"), (std::vector<std::string>{"alpha", "beta"}));

    std::filesystem::remove_all(dir);
}

TEST(DbRecordDocument, MissingFileIsIoErrorAndKeepsRecords) {
    LinesDocument document = withOneLine("kept");
    auto read = document.readFromFile("/nonexistent-tk4cpp-recorddoc/none.txt");
    ASSERT_FALSE(read.has_value());
    EXPECT_EQ(read.error().code, DB::ErrorCode::IoError);
    EXPECT_EQ(texts(document.records(), "line"), (std::vector<std::string>{"kept"}));
}

TEST(DbRecordDocument, ParseErrorNamesTheFileAndKeepsRecords) {
    const auto dir = freshDirectory();
    const auto path = dir / "bad.txt";
    {
        // Binary mode: text mode on Windows would write "\r\n", and the line parser would see "BAD\r".
        std::ofstream out(path, std::ios::binary);
        out << "ok\nBAD\n";
    }
    LinesDocument document = withOneLine("kept");
    auto read = document.readFromFile(path);
    ASSERT_FALSE(read.has_value());
    EXPECT_EQ(read.error().code, DB::ErrorCode::FormatError);
    EXPECT_NE(read.error().message.find("bad.txt"), std::string::npos) << read.error().message;
    EXPECT_EQ(texts(document.records(), "line"), (std::vector<std::string>{"kept"}));

    std::filesystem::remove_all(dir);
}

TEST(DbRecordDocument, FailedWriteIsIoErrorAndCreatesNothing) {
    const auto dir = freshDirectory();
    const auto path = dir / "missing-subdir" / "out.txt";  // the directory does not exist
    LinesDocument document = withOneLine("x");
    auto written = document.writeToFile(path);
    ASSERT_FALSE(written.has_value());
    EXPECT_EQ(written.error().code, DB::ErrorCode::IoError);
    EXPECT_FALSE(std::filesystem::exists(path));
    EXPECT_FALSE(std::filesystem::exists(path.string() + ".tmp"));

    std::filesystem::remove_all(dir);
}

TEST(DbRecordDocument, ReadFromCopiesRecordsAcrossFormats) {
    const LinesDocument source = withOneLine("shared");
    LinesDocument other("text");  // a different format with another column name
    auto copied = other.readFrom(source);
    ASSERT_TRUE(copied.has_value());
    EXPECT_EQ(texts(other.records(), "line"), (std::vector<std::string>{"shared"}));

    // A copy, not a view: changing the target does not change the source.
    other.setRecords({});
    EXPECT_EQ(texts(source.records(), "line"), (std::vector<std::string>{"shared"}));
}

TEST(DbRecordDocument, ReadFromSharedPointerCopiesAndNullIsInvalidArgument) {
    auto source = std::make_shared<const LinesDocument>(withOneLine("from-shared"));
    LinesDocument target("line");
    ASSERT_TRUE(target.readFrom(source).has_value());
    EXPECT_EQ(texts(target.records(), "line"), (std::vector<std::string>{"from-shared"}));

    const std::shared_ptr<const DB::RecordDocument> nothing;
    auto result = target.readFrom(nothing);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, DB::ErrorCode::InvalidArgument);
}

TEST(DbRecordDocument, WriteToReferenceAndSharedTargetCopiesRecords) {
    const LinesDocument source = withOneLine("out");

    LinesDocument reference("line");
    ASSERT_TRUE(source.writeTo(reference).has_value());
    EXPECT_EQ(texts(reference.records(), "line"), (std::vector<std::string>{"out"}));

    auto shared = std::make_shared<LinesDocument>("line");
    ASSERT_TRUE(source.writeTo(shared).has_value());
    EXPECT_EQ(texts(shared->records(), "line"), (std::vector<std::string>{"out"}));

    const std::shared_ptr<DB::RecordDocument> nothing;
    auto result = source.writeTo(nothing);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, DB::ErrorCode::InvalidArgument);
}

TEST(DbRecordDocument, ReadFromItselfKeepsRecords) {
    LinesDocument document = withOneLine("self");
    ASSERT_TRUE(document.readFrom(document).has_value());
    EXPECT_EQ(texts(document.records(), "line"), (std::vector<std::string>{"self"}));
}
