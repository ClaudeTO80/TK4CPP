/**
 * @file CsvTest.cpp
 * @brief GoogleTest cases for TK4CPP::CSV::Table, parsing, writing, cell access and error reporting.
 */
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "TK4CPP/CSV/Table.h"

namespace csv = TK4CPP::CSV;

namespace {

/**
 * @brief Path of a scratch file unique to one test, removed when the object goes out of scope.
 */
class ScratchFile {
public:
    explicit ScratchFile(const std::string& name)
        : path_(std::filesystem::temp_directory_path() / ("tk4cpp_csv_test_" + name + ".csv")) {
        std::filesystem::remove(path_);
    }
    ~ScratchFile() { std::filesystem::remove(path_); }
    const std::filesystem::path& path() const { return path_; }

private:
    std::filesystem::path path_;
};

} // namespace

// ---------------------------------------------------------------------------
// Parsing
// ---------------------------------------------------------------------------

TEST(CsvTable, ParseWithHeaderSeparatesHeaderFromRows) {
    auto table = csv::Table::parse("name,age\nAnna,31\nLuca,40\n");
    ASSERT_TRUE(table.has_value()) << table.error().message;
    EXPECT_TRUE(table->hasHeader());
    EXPECT_EQ(table->rowCount(), 2u);
    EXPECT_EQ(table->columnCount(), 2u);
    EXPECT_EQ(table->columnNames(), (std::vector<std::string>{"name", "age"}));
    EXPECT_EQ(table->cell(1, "age").value(), "40");
    EXPECT_EQ(table->cell(0, 0).value(), "Anna");
}

TEST(CsvTable, ParseWithoutHeaderKeepsEveryRecordAsData) {
    csv::ParseOptions options;
    options.hasHeader = false;
    auto table = csv::Table::parse("a,b\n1,2\n3,4\n", options);
    ASSERT_TRUE(table.has_value()) << table.error().message;
    EXPECT_FALSE(table->hasHeader());
    EXPECT_EQ(table->rowCount(), 3u);
    EXPECT_TRUE(table->columnNames().empty());
    EXPECT_EQ(table->cell(0, 1).value(), "b");
}

TEST(CsvTable, EmptyInputGivesEmptyTable) {
    auto table = csv::Table::parse("");
    ASSERT_TRUE(table.has_value()) << table.error().message;
    EXPECT_EQ(table->rowCount(), 0u);
    EXPECT_EQ(table->columnCount(), 0u);
    EXPECT_TRUE(table->columnNames().empty());
}

TEST(CsvTable, HeaderOnlyInputHasNoRows) {
    auto table = csv::Table::parse("name,age\n");
    ASSERT_TRUE(table.has_value()) << table.error().message;
    EXPECT_EQ(table->rowCount(), 0u);
    EXPECT_EQ(table->columnCount(), 2u);
}

TEST(CsvTable, QuotedFieldsKeepSeparatorsQuotesAndLineBreaks) {
    // The single record must be data, not a header, so hasHeader is off here.
    csv::ParseOptions options;
    options.hasHeader = false;
    auto table = csv::Table::parse("\"x,y\",\"he said \"\"hi\"\"\",\"line1\nline2\"\n", options);
    ASSERT_TRUE(table.has_value()) << table.error().message;
    ASSERT_EQ(table->rowCount(), 1u);
    EXPECT_EQ(table->cell(0, 0).value(), "x,y");
    EXPECT_EQ(table->cell(0, 1).value(), "he said \"hi\"");
    EXPECT_EQ(table->cell(0, 2).value(), "line1\nline2");
}

TEST(CsvTable, CustomSeparatorIsUsed) {
    csv::ParseOptions options;
    options.separator = ';';
    auto table = csv::Table::parse("a;b\n1,5;2\n", options);
    ASSERT_TRUE(table.has_value()) << table.error().message;
    EXPECT_EQ(table->options().separator, ';');
    EXPECT_EQ(table->cell(0, 0).value(), "1,5");
    EXPECT_EQ(table->cell(0, 1).value(), "2");
}

TEST(CsvTable, TrimSpacesRemovesSpacesAroundUnquotedFields) {
    csv::ParseOptions trimmed;
    trimmed.hasHeader = false;
    trimmed.trimSpaces = true;
    auto withTrim = csv::Table::parse(" a , b \n", trimmed);
    ASSERT_TRUE(withTrim.has_value()) << withTrim.error().message;
    EXPECT_EQ(withTrim->cell(0, 0).value(), "a");
    EXPECT_EQ(withTrim->cell(0, 1).value(), "b");

    csv::ParseOptions kept;
    kept.hasHeader = false;
    auto withoutTrim = csv::Table::parse(" a , b \n", kept);
    ASSERT_TRUE(withoutTrim.has_value()) << withoutTrim.error().message;
    EXPECT_EQ(withoutTrim->cell(0, 0).value(), " a ");
}

TEST(CsvTable, EmptyLinesAreSkipped) {
    auto table = csv::Table::parse("a,b\n\n1,2\n\n");
    ASSERT_TRUE(table.has_value()) << table.error().message;
    EXPECT_EQ(table->rowCount(), 1u);
    EXPECT_EQ(table->cell(0, 0).value(), "1");
}

TEST(CsvTable, CrLfLineEndingsAreAccepted) {
    auto table = csv::Table::parse("a,b\r\n1,2\r\n");
    ASSERT_TRUE(table.has_value()) << table.error().message;
    EXPECT_EQ(table->columnNames(), (std::vector<std::string>{"a", "b"}));
    EXPECT_EQ(table->cell(0, 1).value(), "2");
}

TEST(CsvTable, Utf8ByteOrderMarkIsRemoved) {
    auto table = csv::Table::parse("\xEF\xBB\xBFname,age\nAnna,31\n");
    ASSERT_TRUE(table.has_value()) << table.error().message;
    EXPECT_EQ(table->columnNames().front(), "name");
    EXPECT_EQ(table->cell(0, "name").value(), "Anna");
}

TEST(CsvTable, RaggedRowsAreKeptAsTheyAre) {
    auto table = csv::Table::parse("a,b,c\n1,2\n");
    ASSERT_TRUE(table.has_value()) << table.error().message;
    EXPECT_EQ(table->columnCount(), 3u);
    EXPECT_EQ(table->row(0).value().size(), 2u);
    auto missing = table->cell(0, 2);
    ASSERT_FALSE(missing.has_value());
    EXPECT_EQ(missing.error().code, csv::ErrorCode::ColumnOutOfRange);
}

TEST(CsvTable, ColumnCountWithoutHeaderIsWidestRow) {
    csv::ParseOptions options;
    options.hasHeader = false;
    auto table = csv::Table::parse("1\n1,2,3\n1,2\n", options);
    ASSERT_TRUE(table.has_value()) << table.error().message;
    EXPECT_EQ(table->columnCount(), 3u);
}

// ---------------------------------------------------------------------------
// Cell access and errors
// ---------------------------------------------------------------------------

TEST(CsvTable, CellByNameWithoutHeaderFailsWithNoHeader) {
    csv::ParseOptions options;
    options.hasHeader = false;
    auto table = csv::Table::parse("a,b\n", options);
    ASSERT_TRUE(table.has_value()) << table.error().message;
    auto result = table->cell(0, "a");
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, csv::ErrorCode::NoHeader);
}

TEST(CsvTable, UnknownColumnNameFailsWithColumnNotFound) {
    auto table = csv::Table::parse("name,age\nAnna,31\n");
    ASSERT_TRUE(table.has_value()) << table.error().message;
    auto result = table->cell(0, "city");
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, csv::ErrorCode::ColumnNotFound);
}

TEST(CsvTable, RowIndexOutOfRangeIsReportedByEveryAccessor) {
    auto table = csv::Table::parse("a\n1\n");
    ASSERT_TRUE(table.has_value()) << table.error().message;
    EXPECT_EQ(table->cell(5, 0).error().code, csv::ErrorCode::RowOutOfRange);
    EXPECT_EQ(table->cell(5, "a").error().code, csv::ErrorCode::RowOutOfRange);
    EXPECT_EQ(table->row(5).error().code, csv::ErrorCode::RowOutOfRange);
    EXPECT_EQ(table->setCell(5, 0, "x").error().code, csv::ErrorCode::RowOutOfRange);
    EXPECT_EQ(table->removeRow(5).error().code, csv::ErrorCode::RowOutOfRange);
}

TEST(CsvTable, SetCellReplacesValueByIndexAndByName) {
    auto table = csv::Table::parse("name,age\nAnna,31\n");
    ASSERT_TRUE(table.has_value()) << table.error().message;
    ASSERT_TRUE(table->setCell(0, 1, "32").has_value());
    ASSERT_TRUE(table->setCell(0, "name", "Anne").has_value());
    EXPECT_EQ(table->cell(0, "name").value(), "Anne");
    EXPECT_EQ(table->cell(0, "age").value(), "32");
}

TEST(CsvTable, SetCellDoesNotGrowARow) {
    auto table = csv::Table::parse("a,b\n1,2\n");
    ASSERT_TRUE(table.has_value()) << table.error().message;
    auto result = table->setCell(0, 2, "3");
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, csv::ErrorCode::ColumnOutOfRange);
    EXPECT_EQ(table->row(0).value().size(), 2u);
}

TEST(CsvTable, AppendAndRemoveRows) {
    auto table = csv::Table::parse("a,b\n1,2\n3,4\n");
    ASSERT_TRUE(table.has_value()) << table.error().message;
    table->appendRow({"5", "6"});
    EXPECT_EQ(table->rowCount(), 3u);
    EXPECT_EQ(table->cell(2, "a").value(), "5");
    ASSERT_TRUE(table->removeRow(0).has_value());
    EXPECT_EQ(table->rowCount(), 2u);
    EXPECT_EQ(table->cell(0, "a").value(), "3");
}

TEST(CsvTable, ErrorCodeNamesAreStable) {
    EXPECT_EQ(csv::toString(csv::ErrorCode::IoError), "IoError");
    EXPECT_EQ(csv::toString(csv::ErrorCode::ParseError), "ParseError");
    EXPECT_EQ(csv::toString(csv::ErrorCode::WriteError), "WriteError");
    EXPECT_EQ(csv::toString(csv::ErrorCode::RowOutOfRange), "RowOutOfRange");
    EXPECT_EQ(csv::toString(csv::ErrorCode::ColumnOutOfRange), "ColumnOutOfRange");
    EXPECT_EQ(csv::toString(csv::ErrorCode::NoHeader), "NoHeader");
    EXPECT_EQ(csv::toString(csv::ErrorCode::ColumnNotFound), "ColumnNotFound");
}

// ---------------------------------------------------------------------------
// Writing and round trips
// ---------------------------------------------------------------------------

TEST(CsvTable, ToStringWritesHeaderThenRowsWithLfEndings) {
    auto table = csv::Table::parse("name,age\nAnna,31\nLuca,40\n");
    ASSERT_TRUE(table.has_value()) << table.error().message;
    auto text = table->toString();
    ASSERT_TRUE(text.has_value()) << text.error().message;
    EXPECT_EQ(*text, "name,age\nAnna,31\nLuca,40\n");
}

TEST(CsvTable, ToStringWithoutHeaderWritesOnlyRows) {
    csv::ParseOptions options;
    options.hasHeader = false;
    auto table = csv::Table::parse("1,2\n3,4\n", options);
    ASSERT_TRUE(table.has_value()) << table.error().message;
    auto text = table->toString();
    ASSERT_TRUE(text.has_value()) << text.error().message;
    EXPECT_EQ(*text, "1,2\n3,4\n");
}

TEST(CsvTable, ToStringQuotesFieldsThatNeedIt) {
    csv::ParseOptions options;
    options.hasHeader = false;
    auto table = csv::Table::parse("", options);
    ASSERT_TRUE(table.has_value()) << table.error().message;
    table->appendRow({"x,y", "he said \"hi\"", "line1\nline2", "plain"});
    auto text = table->toString();
    ASSERT_TRUE(text.has_value()) << text.error().message;
    EXPECT_EQ(*text, "\"x,y\",\"he said \"\"hi\"\"\",\"line1\nline2\",plain\n");
}

TEST(CsvTable, ToStringQuotesOnlyWhatContainsTheConfiguredSeparator) {
    csv::ParseOptions options;
    options.separator = ';';
    auto table = csv::Table::parse("a;b\n1,5;2\n", options);
    ASSERT_TRUE(table.has_value()) << table.error().message;
    // "1,5" holds a comma, which is not the separator here, so it is written unquoted.
    auto plain = table->toString();
    ASSERT_TRUE(plain.has_value()) << plain.error().message;
    EXPECT_EQ(*plain, "a;b\n1,5;2\n");

    // A field that holds the configured separator must be quoted.
    table->appendRow({"x;y", "z"});
    auto quoted = table->toString();
    ASSERT_TRUE(quoted.has_value()) << quoted.error().message;
    EXPECT_EQ(*quoted, "a;b\n1,5;2\n\"x;y\";z\n");
}

TEST(CsvTable, ParseWriteParseRoundTripKeepsEveryCell) {
    const std::string source =
        "id,name,note\n"
        "1,\"Rossi, Mario\",\"said \"\"ciao\"\"\"\n"
        "2,Bianchi,\"multi\nline\"\n";
    auto first = csv::Table::parse(source);
    ASSERT_TRUE(first.has_value()) << first.error().message;
    auto text = first->toString();
    ASSERT_TRUE(text.has_value()) << text.error().message;
    auto second = csv::Table::parse(*text);
    ASSERT_TRUE(second.has_value()) << second.error().message;
    EXPECT_EQ(second->columnNames(), first->columnNames());
    ASSERT_EQ(second->rowCount(), first->rowCount());
    for (std::size_t r = 0; r < first->rowCount(); ++r) {
        EXPECT_EQ(second->row(r).value(), first->row(r).value()) << "row " << r;
    }
}

TEST(CsvTable, SingleEmptyCellRowSurvivesARoundTrip) {
    csv::ParseOptions options;
    options.hasHeader = false;
    auto table = csv::Table::parse("", options);
    ASSERT_TRUE(table.has_value()) << table.error().message;
    table->appendRow({""});
    table->appendRow({"x"});
    auto text = table->toString();
    ASSERT_TRUE(text.has_value()) << text.error().message;
    EXPECT_EQ(*text, "\"\"\nx\n");
    auto reparsed = csv::Table::parse(*text, options);
    ASSERT_TRUE(reparsed.has_value()) << reparsed.error().message;
    ASSERT_EQ(reparsed->rowCount(), 2u);
    EXPECT_EQ(reparsed->cell(0, 0).value(), "");
    EXPECT_EQ(reparsed->cell(1, 0).value(), "x");
}

TEST(CsvTable, RowWithNoCellsIsSkippedOnReparse) {
    // Documented limitation: a row with no cells is written as an empty line, and parse() skips it.
    csv::ParseOptions options;
    options.hasHeader = false;
    auto table = csv::Table::parse("", options);
    ASSERT_TRUE(table.has_value()) << table.error().message;
    table->appendRow({});
    table->appendRow({"x"});
    auto text = table->toString();
    ASSERT_TRUE(text.has_value()) << text.error().message;
    EXPECT_EQ(*text, "\nx\n");
    auto reparsed = csv::Table::parse(*text, options);
    ASSERT_TRUE(reparsed.has_value()) << reparsed.error().message;
    EXPECT_EQ(reparsed->rowCount(), 1u);
}

TEST(CsvTable, UnterminatedQuotedFieldIsParseError) {
    csv::ParseOptions options;
    options.hasHeader = false;
    auto table = csv::Table::parse("\"abc,def\n1,2\n", options);
    ASSERT_FALSE(table.has_value());
    EXPECT_EQ(table.error().code, csv::ErrorCode::ParseError);
}

TEST(CsvTable, BareCarriageReturnOutsideQuotesIsParseError) {
    csv::ParseOptions options;
    options.hasHeader = false;
    auto table = csv::Table::parse("a\rb,c\n", options);
    ASSERT_FALSE(table.has_value());
    EXPECT_EQ(table.error().code, csv::ErrorCode::ParseError);
}

TEST(CsvTable, CarriageReturnInsideQuotesIsKept) {
    csv::ParseOptions options;
    options.hasHeader = false;
    auto table = csv::Table::parse("\"a\rb\",c\n", options);
    ASSERT_TRUE(table.has_value()) << table.error().message;
    EXPECT_EQ(table->cell(0, 0).value(), "a\rb");
    EXPECT_EQ(table->cell(0, 1).value(), "c");
}

TEST(CsvTable, FieldWithCarriageReturnIsWrittenQuotedAndSurvives) {
    csv::ParseOptions options;
    options.hasHeader = false;
    auto table = csv::Table::parse("", options);
    ASSERT_TRUE(table.has_value()) << table.error().message;
    table->appendRow({"a\rb"});
    auto text = table->toString();
    ASSERT_TRUE(text.has_value()) << text.error().message;
    EXPECT_EQ(*text, "\"a\rb\"\n");
    auto reparsed = csv::Table::parse(*text, options);
    ASSERT_TRUE(reparsed.has_value()) << reparsed.error().message;
    EXPECT_EQ(reparsed->cell(0, 0).value(), "a\rb");
}

TEST(CsvTable, LeadingAndTrailingSpacesSurviveAReadWithTrimSpaces) {
    csv::ParseOptions options;
    options.hasHeader = false;
    auto table = csv::Table::parse("", options);
    ASSERT_TRUE(table.has_value()) << table.error().message;
    table->appendRow({"  padded  ", "x"});
    auto text = table->toString();
    ASSERT_TRUE(text.has_value()) << text.error().message;
    csv::ParseOptions trimmed = options;
    trimmed.trimSpaces = true;
    auto reparsed = csv::Table::parse(*text, trimmed);
    ASSERT_TRUE(reparsed.has_value()) << reparsed.error().message;
    EXPECT_EQ(reparsed->cell(0, 0).value(), "  padded  ");
    EXPECT_EQ(reparsed->cell(0, 1).value(), "x");
}

// ---------------------------------------------------------------------------
// Files
// ---------------------------------------------------------------------------

TEST(CsvTable, SaveAndLoadRoundTripThroughAFile) {
    ScratchFile file("roundtrip");
    auto table = csv::Table::parse("name,age\nAnna,31\n");
    ASSERT_TRUE(table.has_value()) << table.error().message;
    table->appendRow({"Luca", "40"});
    ASSERT_TRUE(table->save(file.path()).has_value());

    auto loaded = csv::Table::load(file.path());
    ASSERT_TRUE(loaded.has_value()) << loaded.error().message;
    EXPECT_EQ(loaded->rowCount(), 2u);
    EXPECT_EQ(loaded->cell(1, "name").value(), "Luca");
}

TEST(CsvTable, SaveReplacesExistingContents) {
    ScratchFile file("replace");
    {
        std::ofstream old(file.path());
        old << "previous,contents,that,are,much,longer,than,the,new,table\n1,2,3,4,5,6,7,8,9,10\n";
    }
    auto table = csv::Table::parse("a\n1\n");
    ASSERT_TRUE(table.has_value()) << table.error().message;
    ASSERT_TRUE(table->save(file.path()).has_value());
    auto loaded = csv::Table::load(file.path());
    ASSERT_TRUE(loaded.has_value()) << loaded.error().message;
    EXPECT_EQ(loaded->columnNames(), (std::vector<std::string>{"a"}));
}

TEST(CsvTable, Utf16WithByteOrderMarkIsLoadedAsUtf8) {
    ScratchFile file("utf16");
    // UTF-16 little endian with BOM and CRLF line endings, as written by spreadsheet "Unicode text" export.
    const char16_t text[] = u"name;city\r\nÀnna;Roma\r\n";
    {
        std::ofstream out(file.path(), std::ios::binary);
        out.put('\xFF');
        out.put('\xFE');
        for (const char16_t* p = text; *p != u'\0'; ++p) {
            out.put(static_cast<char>(*p & 0xFF));
            out.put(static_cast<char>(*p >> 8));
        }
    }
    csv::ParseOptions options;
    options.separator = ';';
    auto loaded = csv::Table::load(file.path(), options);
    ASSERT_TRUE(loaded.has_value()) << loaded.error().message;
    ASSERT_EQ(loaded->rowCount(), 1u);
    EXPECT_EQ(loaded->cell(0, "name").value(), "\xC3\x80nna"); // U+00C0 in UTF-8
    EXPECT_EQ(loaded->cell(0, "city").value(), "Roma");
}

TEST(CsvTable, LoadingAnEmptyFileGivesAnEmptyTable) {
    ScratchFile file("empty");
    { std::ofstream create(file.path()); }
    auto loaded = csv::Table::load(file.path());
    ASSERT_TRUE(loaded.has_value()) << loaded.error().message;
    EXPECT_EQ(loaded->rowCount(), 0u);
}

TEST(CsvTable, LoadingAMissingFileFailsWithIoError) {
    ScratchFile file("missing");
    auto loaded = csv::Table::load(file.path());
    ASSERT_FALSE(loaded.has_value());
    EXPECT_EQ(loaded.error().code, csv::ErrorCode::IoError);
}

TEST(CsvTable, SavingToAMissingDirectoryFailsWithIoError) {
    auto table = csv::Table::parse("a\n1\n");
    ASSERT_TRUE(table.has_value()) << table.error().message;
    auto saved = table->save(std::filesystem::temp_directory_path() / "tk4cpp_no_such_dir" / "out.csv");
    ASSERT_FALSE(saved.has_value());
    EXPECT_EQ(saved.error().code, csv::ErrorCode::IoError);
}
