/**
 * @file CsvTest.cpp
 * @brief GoogleTest cases for TK4CPP::CSV::Table, parsing, writing, cell access and error reporting.
 */
#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <random>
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

// ---------------------------------------------------------------------------
// Typed access
// ---------------------------------------------------------------------------

TEST(CsvTable, AsConvertsIntegersAndFloatingPointCells) {
    auto table = csv::Table::parse("n,x\n42,2.5\n-7,1e3\n");
    ASSERT_TRUE(table.has_value()) << table.error().message;
    EXPECT_EQ(table->as<int>(0, "n").value(), 42);
    EXPECT_DOUBLE_EQ(table->as<double>(0, 1).value(), 2.5);
    EXPECT_EQ(table->as<long long>(1, "n").value(), -7);
    EXPECT_DOUBLE_EQ(table->as<double>(1, "x").value(), 1000.0);
}

TEST(CsvTable, AsRejectsTextThatIsNotExactlyOneNumber) {
    auto table = csv::Table::parse("v\n7abc\n 7\n+7\n\"\"\n");
    ASSERT_TRUE(table.has_value()) << table.error().message;
    EXPECT_EQ(table->as<int>(0, "v").error().code, csv::ErrorCode::ConversionError);
    EXPECT_EQ(table->as<int>(1, "v").error().code, csv::ErrorCode::ConversionError);
    EXPECT_EQ(table->as<int>(2, "v").error().code, csv::ErrorCode::ConversionError);
    EXPECT_EQ(table->as<int>(3, "v").error().code, csv::ErrorCode::ConversionError);
}

TEST(CsvTable, AsReportsRangeAndNameErrorsBeforeConverting) {
    auto table = csv::Table::parse("v\n1\n");
    ASSERT_TRUE(table.has_value()) << table.error().message;
    EXPECT_EQ(table->as<int>(5, "v").error().code, csv::ErrorCode::RowOutOfRange);
    EXPECT_EQ(table->as<int>(0, "missing").error().code, csv::ErrorCode::ColumnNotFound);
    EXPECT_EQ(table->as<int>(0, 3u).error().code, csv::ErrorCode::ColumnOutOfRange);
}

// ---------------------------------------------------------------------------
// Column operations
// ---------------------------------------------------------------------------

TEST(CsvTable, ColumnReturnsOneEntryPerRowAndPadsShortRowsWithEmpty) {
    auto table = csv::Table::parse("a,b\n1,2\n3\n");
    ASSERT_TRUE(table.has_value()) << table.error().message;
    auto byIndex = table->column(1u);
    ASSERT_TRUE(byIndex.has_value()) << byIndex.error().message;
    EXPECT_EQ(*byIndex, (std::vector<std::string>{"2", ""}));
    EXPECT_EQ(table->column("a").value(), (std::vector<std::string>{"1", "3"}));
    EXPECT_EQ(table->column(9u).error().code, csv::ErrorCode::ColumnOutOfRange);
}

TEST(CsvTable, AddColumnAppendsFillAndPadsShortRows) {
    auto table = csv::Table::parse("a,b\n1\n2,3\n");
    ASSERT_TRUE(table.has_value()) << table.error().message;
    ASSERT_TRUE(table->addColumn("c", "x").has_value());
    EXPECT_EQ(table->columnNames(), (std::vector<std::string>{"a", "b", "c"}));
    EXPECT_EQ(table->row(0).value(), (std::vector<std::string>{"1", "", "x"}));
    EXPECT_EQ(table->row(1).value(), (std::vector<std::string>{"2", "3", "x"}));
}

TEST(CsvTable, AddColumnReportsDuplicateEmptyAndHeaderlessAndWideRows) {
    auto table = csv::Table::parse("a,b\n1,2\n");
    ASSERT_TRUE(table.has_value()) << table.error().message;
    EXPECT_EQ(table->addColumn("a").error().code, csv::ErrorCode::DuplicateColumn);
    EXPECT_EQ(table->addColumn("").error().code, csv::ErrorCode::InvalidHeader);

    auto wide = csv::Table::parse("a\n1,2\n");
    ASSERT_TRUE(wide.has_value()) << wide.error().message;
    EXPECT_EQ(wide->addColumn("b").error().code, csv::ErrorCode::ColumnCountMismatch);

    auto headerless = csv::Table::parse("1,2\n", csv::ParseOptions{.hasHeader = false});
    ASSERT_TRUE(headerless.has_value()) << headerless.error().message;
    EXPECT_EQ(headerless->addColumn("c").error().code, csv::ErrorCode::NoHeader);
}

TEST(CsvTable, RemoveColumnByIndexAndNameUpdatesHeaderAndRows) {
    auto table = csv::Table::parse("a,b,c\n1,2,3\n4,5,6\n");
    ASSERT_TRUE(table.has_value()) << table.error().message;
    ASSERT_TRUE(table->removeColumn("b").has_value());
    EXPECT_EQ(table->columnNames(), (std::vector<std::string>{"a", "c"}));
    EXPECT_EQ(table->row(1).value(), (std::vector<std::string>{"4", "6"}));
    ASSERT_TRUE(table->removeColumn(0u).has_value());
    EXPECT_EQ(table->row(0).value(), (std::vector<std::string>{"3"}));
    EXPECT_EQ(table->removeColumn(4u).error().code, csv::ErrorCode::ColumnOutOfRange);
    EXPECT_EQ(table->removeColumn("zz").error().code, csv::ErrorCode::ColumnNotFound);
}

TEST(CsvTable, RemoveColumnWorksOnHeaderlessTables) {
    auto table = csv::Table::parse("1,2\n3,4\n", csv::ParseOptions{.hasHeader = false});
    ASSERT_TRUE(table.has_value()) << table.error().message;
    ASSERT_TRUE(table->removeColumn(0u).has_value());
    EXPECT_EQ(table->row(0).value(), (std::vector<std::string>{"2"}));
    EXPECT_EQ(table->row(1).value(), (std::vector<std::string>{"4"}));
}

TEST(CsvTable, RenameColumnRejectsDuplicatesAndHeaderlessTables) {
    auto table = csv::Table::parse("a,b\n1,2\n");
    ASSERT_TRUE(table.has_value()) << table.error().message;
    ASSERT_TRUE(table->renameColumn(0u, "z").has_value());
    EXPECT_EQ(table->cell(0, "z").value(), "1");
    EXPECT_EQ(table->renameColumn(1u, "z").error().code, csv::ErrorCode::DuplicateColumn);
    EXPECT_EQ(table->renameColumn(1u, "").error().code, csv::ErrorCode::InvalidHeader);
    EXPECT_EQ(table->renameColumn(7u, "q").error().code, csv::ErrorCode::ColumnOutOfRange);

    auto headerless = csv::Table::parse("1,2\n", csv::ParseOptions{.hasHeader = false});
    ASSERT_TRUE(headerless.has_value()) << headerless.error().message;
    EXPECT_EQ(headerless->renameColumn(0u, "x").error().code, csv::ErrorCode::NoHeader);
}

TEST(CsvTable, SetColumnNamesTurnsOnTheHeaderOfAHeaderlessTable) {
    auto table = csv::Table::parse("1,2\n3,4\n", csv::ParseOptions{.hasHeader = false});
    ASSERT_TRUE(table.has_value()) << table.error().message;
    ASSERT_TRUE(table->setColumnNames({"x", "y"}).has_value());
    EXPECT_TRUE(table->hasHeader());
    EXPECT_EQ(table->rowCount(), 2u);
    EXPECT_EQ(table->cell(0, "x").value(), "1");
    EXPECT_EQ(table->cell(1, "y").value(), "4");
}

TEST(CsvTable, SetColumnNamesRejectsDuplicatesEmptyNamesAndTooFewNames) {
    auto table = csv::Table::parse("a,b,c\n1,2,3\n");
    ASSERT_TRUE(table.has_value()) << table.error().message;
    EXPECT_EQ(table->setColumnNames({"x", "x", "y"}).error().code, csv::ErrorCode::DuplicateColumn);
    EXPECT_EQ(table->setColumnNames({"x", "", "y"}).error().code, csv::ErrorCode::InvalidHeader);
    EXPECT_EQ(table->setColumnNames({"x", "y"}).error().code, csv::ErrorCode::ColumnCountMismatch);
    EXPECT_EQ(table->columnNames(), (std::vector<std::string>{"a", "b", "c"})) << "failed calls must not change the header";
}

TEST(CsvTable, InsertRowPlacesTheRowAndAcceptsTheEndPosition) {
    auto table = csv::Table::parse("a\n1\n2\n");
    ASSERT_TRUE(table.has_value()) << table.error().message;
    ASSERT_TRUE(table->insertRow(0, {"0"}).has_value());
    ASSERT_TRUE(table->insertRow(table->rowCount(), {"9"}).has_value());
    EXPECT_EQ(table->rowCount(), 4u);
    EXPECT_EQ(table->cell(0, 0).value(), "0");
    EXPECT_EQ(table->cell(3, 0).value(), "9");
    EXPECT_EQ(table->insertRow(10, {"x"}).error().code, csv::ErrorCode::RowOutOfRange);
}

TEST(CsvTable, ValidateHeaderReportsDuplicateAndEmptyNamesButLookupsUseTheFirstMatch) {
    auto repeated = csv::Table::parse("a,a\n1,2\n");
    ASSERT_TRUE(repeated.has_value()) << repeated.error().message;
    EXPECT_EQ(repeated->validateHeader().error().code, csv::ErrorCode::DuplicateColumn);
    EXPECT_EQ(repeated->cell(0, "a").value(), "1");

    auto empty = csv::Table::parse("a,\n1,2\n");
    ASSERT_TRUE(empty.has_value()) << empty.error().message;
    EXPECT_EQ(empty->validateHeader().error().code, csv::ErrorCode::InvalidHeader);

    auto clean = csv::Table::parse("a,b\n1,2\n");
    ASSERT_TRUE(clean.has_value()) << clean.error().message;
    EXPECT_TRUE(clean->validateHeader().has_value());
}

// ---------------------------------------------------------------------------
// Row views and iteration
// ---------------------------------------------------------------------------

TEST(CsvTable, RowViewAndForEachRowReadWithoutCopying) {
    auto table = csv::Table::parse("a,b\n1,2\n3,4\n5,6\n");
    ASSERT_TRUE(table.has_value()) << table.error().message;
    auto view = table->rowView(1);
    ASSERT_TRUE(view.has_value()) << view.error().message;
    EXPECT_EQ(view->size(), 2u);
    EXPECT_EQ((*view)[1], "4");
    EXPECT_EQ(table->rowView(3).error().code, csv::ErrorCode::RowOutOfRange);

    int sum = 0;
    std::size_t visited = 0;
    table->forEachRow([&](std::size_t index, std::span<const std::string> cells) {
        EXPECT_EQ(index, visited);
        sum += std::stoi(cells[0]);
        ++visited;
    });
    EXPECT_EQ(visited, 3u);
    EXPECT_EQ(sum, 9);
}

// ---------------------------------------------------------------------------
// Ragged rows
// ---------------------------------------------------------------------------

TEST(CsvTable, PadPolicyWidensShortRowsToTheHeaderAndKeepsLongerRows) {
    auto table = csv::Table::parse("a,b,c\n1\n1,2,3,4\n",
                                   csv::ParseOptions{.raggedRows = csv::RaggedRows::Pad});
    ASSERT_TRUE(table.has_value()) << table.error().message;
    EXPECT_EQ(table->row(0).value(), (std::vector<std::string>{"1", "", ""}));
    EXPECT_EQ(table->row(1).value(), (std::vector<std::string>{"1", "2", "3", "4"}));
}

TEST(CsvTable, PadPolicyWithoutHeaderUsesTheWidestRow) {
    auto table = csv::Table::parse("1\n1,2\n",
                                   csv::ParseOptions{.hasHeader = false, .raggedRows = csv::RaggedRows::Pad});
    ASSERT_TRUE(table.has_value()) << table.error().message;
    EXPECT_EQ(table->row(0).value(), (std::vector<std::string>{"1", ""}));
    EXPECT_EQ(table->row(1).value(), (std::vector<std::string>{"1", "2"}));
}

TEST(CsvTable, RejectPolicyFailsOnTheFirstRowOfAnotherWidth) {
    auto table = csv::Table::parse("a,b\n1\n",
                                   csv::ParseOptions{.raggedRows = csv::RaggedRows::Reject});
    ASSERT_FALSE(table.has_value());
    EXPECT_EQ(table.error().code, csv::ErrorCode::ParseError);
}

TEST(CsvTable, RejectPolicyWithoutHeaderUsesTheFirstDataRowAsReference) {
    auto bad = csv::Table::parse("1,2\n3\n", csv::ParseOptions{.hasHeader = false,
                                                              .raggedRows = csv::RaggedRows::Reject});
    EXPECT_EQ(bad.error().code, csv::ErrorCode::ParseError);
    auto good = csv::Table::parse("1,2\n3,4\n", csv::ParseOptions{.hasHeader = false,
                                                                 .raggedRows = csv::RaggedRows::Reject});
    EXPECT_TRUE(good.has_value());
}

// ---------------------------------------------------------------------------
// Line endings, byte order mark and encodings
// ---------------------------------------------------------------------------

TEST(CsvTable, CrLfLineEndingsAreWrittenButQuotedLineBreaksStayLf) {
    auto table = csv::Table::parse("a,b\n\"x\ny\",2\n");
    ASSERT_TRUE(table.has_value()) << table.error().message;
    csv::ParseOptions options = table->options();
    options.lineEnding = csv::LineEnding::CrLf;
    auto crlf = csv::Table::parse("a,b\n\"x\ny\",2\n", options);
    ASSERT_TRUE(crlf.has_value()) << crlf.error().message;
    auto text = crlf->toString();
    ASSERT_TRUE(text.has_value()) << text.error().message;
    EXPECT_EQ(*text, "a,b\r\n\"x\ny\",2\r\n");
    auto back = csv::Table::parse(*text);
    ASSERT_TRUE(back.has_value()) << back.error().message;
    EXPECT_EQ(back->cell(0, 0).value(), "x\ny");
}

TEST(CsvTable, WriteBomPrefixesUtf8OutputAndParsingRemovesIt) {
    auto table = csv::Table::parse("a\nx\n", csv::ParseOptions{.writeBom = true});
    ASSERT_TRUE(table.has_value()) << table.error().message;
    auto text = table->toString();
    ASSERT_TRUE(text.has_value()) << text.error().message;
    EXPECT_EQ(text->substr(0, 3), "\xEF\xBB\xBF");
    auto back = csv::Table::parse(*text);
    ASSERT_TRUE(back.has_value()) << back.error().message;
    EXPECT_EQ(back->columnNames(), (std::vector<std::string>{"a"}));
}

TEST(CsvTable, Windows1252InputIsConvertedToUtf8AndWrittenBackUnchanged) {
    const std::string input = std::string("caf\xE9,\x80 euro\n");
    csv::ParseOptions options;
    options.encoding = csv::TextEncoding::Windows1252;
    auto table = csv::Table::parse(input, options);
    ASSERT_TRUE(table.has_value()) << table.error().message;
    EXPECT_EQ(table->columnNames(), (std::vector<std::string>{"caf\xC3\xA9", "\xE2\x82\xAC euro"}));
    auto text = table->toString();
    ASSERT_TRUE(text.has_value()) << text.error().message;
    EXPECT_EQ(*text, input);
}

TEST(CsvTable, Windows1252UndefinedByteBecomesAC1ControlCharacter) {
    csv::ParseOptions options;
    options.encoding = csv::TextEncoding::Windows1252;
    auto table = csv::Table::parse(std::string("a\n\x81\n", 5), options);
    ASSERT_TRUE(table.has_value()) << table.error().message;
    EXPECT_EQ(table->cell(0, 0).value(), "\xC2\x81");
}

TEST(CsvTable, Windows1252WriteFailsForCharactersWithoutACode) {
    csv::ParseOptions options;
    options.encoding = csv::TextEncoding::Windows1252;
    auto table = csv::Table::parse("a\nx\n", options);
    ASSERT_TRUE(table.has_value()) << table.error().message;
    ASSERT_TRUE(table->setCell(0, 0, "\xE4\xB8\xAD").has_value());  // U+4E2D, not in Windows-1252
    auto text = table->toString();
    ASSERT_FALSE(text.has_value());
    EXPECT_EQ(text.error().code, csv::ErrorCode::WriteError);
}

TEST(CsvTable, InvalidUtf8IsAWriteErrorUnderWindows1252) {
    csv::ParseOptions options;
    options.encoding = csv::TextEncoding::Windows1252;
    auto table = csv::Table::parse("a\nx\n", options);
    ASSERT_TRUE(table.has_value()) << table.error().message;
    ASSERT_TRUE(table->setCell(0, 0, "\xC3").has_value());  // truncated UTF-8 sequence
    EXPECT_EQ(table->toString().error().code, csv::ErrorCode::WriteError);
}

// ---------------------------------------------------------------------------
// Atomic save
// ---------------------------------------------------------------------------

TEST(CsvTable, SaveLeavesNoTemporaryFileBehindOnSuccess) {
    ScratchFile file("no_temp");
    auto table = csv::Table::parse("a\n1\n");
    ASSERT_TRUE(table.has_value()) << table.error().message;
    ASSERT_TRUE(table->save(file.path()).has_value());
    auto temporary = file.path();
    temporary += ".tmp";
    EXPECT_FALSE(std::filesystem::exists(temporary));
}

TEST(CsvTable, FailedSaveLeavesThePreviousFileIntact) {
    ScratchFile file("intact");
    {
        std::ofstream out(file.path());
        out << "old\n";
    }
    auto temporary = file.path();
    temporary += ".tmp";
    // A directory where the temporary file should go makes the write fail before the target is touched.
    std::filesystem::create_directory(temporary);

    auto table = csv::Table::parse("new\n1\n");
    ASSERT_TRUE(table.has_value()) << table.error().message;
    auto saved = table->save(file.path());
    std::filesystem::remove_all(temporary);

    ASSERT_FALSE(saved.has_value());
    EXPECT_EQ(saved.error().code, csv::ErrorCode::IoError);
    std::ifstream in(file.path());
    std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    EXPECT_EQ(content, "old\n");
}

// ---------------------------------------------------------------------------
// Formula neutralization
// ---------------------------------------------------------------------------

TEST(CsvTable, NeutralizeFormulaPrefixesRiskyCellsOnly) {
    EXPECT_EQ(csv::neutralizeFormula("=1+1"), "'=1+1");
    EXPECT_EQ(csv::neutralizeFormula("+x"), "'+x");
    EXPECT_EQ(csv::neutralizeFormula("-x"), "'-x");
    EXPECT_EQ(csv::neutralizeFormula("@SUM(A1)"), "'@SUM(A1)");
    EXPECT_EQ(csv::neutralizeFormula("\tx"), "'\tx");
    EXPECT_EQ(csv::neutralizeFormula("\rx"), "'\rx");
    EXPECT_EQ(csv::neutralizeFormula("abc"), "abc");
    EXPECT_EQ(csv::neutralizeFormula("a=b"), "a=b");
    EXPECT_EQ(csv::neutralizeFormula(""), "");
}

// ---------------------------------------------------------------------------
// Property and corpus tests
// ---------------------------------------------------------------------------

TEST(CsvTableProperty, RandomTablesSurviveWriteThenParse) {
    // Fixed seed: a failure is reproducible. Cells mix separators, quotes, line breaks, spaces and UTF-8.
    const std::vector<std::string> alphabet = {"a", "Z", "0", " ", ",", "\"", "\n", "\r", ";", "\xC3\xA9", "x y"};
    std::mt19937 rng(12345);
    std::uniform_int_distribution<int> cellLength(0, 6);
    std::uniform_int_distribution<std::size_t> pick(0, alphabet.size() - 1);
    std::uniform_int_distribution<int> width(1, 5);
    std::uniform_int_distribution<int> height(0, 20);

    for (int iteration = 0; iteration < 300; ++iteration) {
        const int columns = width(rng);
        const int rows = height(rng);
        const auto randomCell = [&] {
            std::string cell;
            const int length = cellLength(rng);
            for (int i = 0; i < length; ++i) {
                cell += alphabet[pick(rng)];
            }
            return cell;
        };
        std::vector<std::string> header;
        for (int c = 0; c < columns; ++c) {
            header.push_back("h" + std::to_string(c));
        }
        csv::Table table;
        ASSERT_TRUE(table.setColumnNames(header).has_value());
        std::vector<std::vector<std::string>> expected;
        for (int r = 0; r < rows; ++r) {
            std::vector<std::string> cells;
            for (int c = 0; c < columns; ++c) {
                cells.push_back(randomCell());
            }
            expected.push_back(cells);
            table.appendRow(cells);
        }

        auto text = table.toString();
        ASSERT_TRUE(text.has_value()) << "iteration " << iteration << ": " << text.error().message;
        auto back = csv::Table::parse(*text);
        ASSERT_TRUE(back.has_value()) << "iteration " << iteration << ": " << back.error().message;
        ASSERT_EQ(back->rowCount(), expected.size()) << "iteration " << iteration;
        for (std::size_t r = 0; r < expected.size(); ++r) {
            ASSERT_EQ(back->row(r).value(), expected[r]) << "iteration " << iteration << ", row " << r;
        }
    }
}

TEST(CsvTableProperty, MalformedInputNeverThrowsAndFailsOnlyWithParseError) {
    const std::vector<std::string> corpus = {
        "a,\"b", "a\rb", "\"a\"b,c\n", "a,b\r\nc\n", "a\"b,c\n", "\"\"\"\n", ",,\n", "\n\n",
        "a,\"b\"\"\n", std::string("\xFF\xFE", 2), "a;b\n", "\"", "\"\"", "a\r\r\nb", std::string(1, '\0') + "x",
    };
    for (const bool header : {true, false}) {
        for (const auto& input : corpus) {
            csv::ParseOptions options;
            options.hasHeader = header;
            const auto table = csv::Table::parse(input, options);
            if (!table.has_value()) {
                EXPECT_EQ(table.error().code, csv::ErrorCode::ParseError) << "input size " << input.size();
            }
        }
    }
}

TEST(CsvTableProperty, MixedLineEndingsAreAcceptedRecordByRecord) {
    auto table = csv::Table::parse("a,b\r\nc,d\ne,f\n");
    ASSERT_TRUE(table.has_value()) << table.error().message;
    EXPECT_EQ(table->rowCount(), 2u);
    EXPECT_EQ(table->cell(1, 1).value(), "f");
}

TEST(CsvTableProperty, LargeTableParsesWithinAGenerousTimeBound) {
    // Smoke guard against accidental quadratic behaviour, not a benchmark: the bound is far above the
    // expected time, so it only trips on a real regression.
    constexpr int kRows = 50000;
    std::string text = "a,b,c,d,e\n";
    for (int r = 0; r < kRows; ++r) {
        text += std::to_string(r) + ",value,\"quoted, field\",3.5,x\n";
    }
    const auto start = std::chrono::steady_clock::now();
    auto table = csv::Table::parse(text);
    const auto elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    ASSERT_TRUE(table.has_value()) << table.error().message;
    EXPECT_EQ(table->rowCount(), static_cast<std::size_t>(kRows));
    RecordProperty("parse_seconds", std::to_string(elapsed));
    EXPECT_LT(elapsed, 10.0);
}

// ---------------------------------------------------------------------------
// Carriage returns after a quote in the middle of a cell (regression)
// ---------------------------------------------------------------------------

TEST(CsvTable, BareCarriageReturnAfterAMidCellQuoteIsParseError) {
    // The quote does not open a quoted field here, so the CR is outside quotes and must be rejected.
    // Before the fix the check treated the CR as quoted and rapidcsv dropped it silently.
    auto table = csv::Table::parse("a\"b\rc\n");
    ASSERT_FALSE(table.has_value());
    EXPECT_EQ(table.error().code, csv::ErrorCode::ParseError);
}

TEST(CsvTable, BareCarriageReturnAfterAMidCellQuoteIsParseErrorWithCustomQuote) {
    csv::ParseOptions options;
    options.quote = '\'';
    auto table = csv::Table::parse("a'b\rc\n", options);
    ASSERT_FALSE(table.has_value());
    EXPECT_EQ(table.error().code, csv::ErrorCode::ParseError);
}

TEST(CsvTable, CarriageReturnInsideAQuotedFieldAfterAMidCellQuoteIsKept) {
    // "x"y opens nothing for the CR that follows, but a real quoted field containing a CR is still kept.
    auto table = csv::Table::parse("a,b\n\"x\rq\",y\n");
    ASSERT_TRUE(table.has_value()) << table.error().message;
    EXPECT_EQ(table->cell(0, "a").value(), "x\rq");
}

// ---------------------------------------------------------------------------
// Quote character option
// ---------------------------------------------------------------------------

TEST(CsvTable, SingleQuoteCharacterParsesQuotedFields) {
    csv::ParseOptions options;
    options.quote = '\'';
    auto table = csv::Table::parse("a,b\n'x,y','it''s'\n", options);
    ASSERT_TRUE(table.has_value()) << table.error().message;
    EXPECT_EQ(table->cell(0, "a").value(), "x,y");
    EXPECT_EQ(table->cell(0, "b").value(), "it's");
}

TEST(CsvTable, DoubleQuoteIsOrdinaryTextWhenTheQuoteIsSingle) {
    csv::ParseOptions options;
    options.quote = '\'';
    auto table = csv::Table::parse("a\n\"plain\"\n", options);
    ASSERT_TRUE(table.has_value()) << table.error().message;
    EXPECT_EQ(table->cell(0, 0).value(), "\"plain\"");
}

TEST(CsvTable, WritingWithASingleQuoteQuotesWithIt) {
    csv::ParseOptions options;
    options.quote = '\'';
    auto table = csv::Table::parse("a,b\n", options);
    ASSERT_TRUE(table.has_value()) << table.error().message;
    table->appendRow({"x,y", "it's"});
    auto text = table->toString();
    ASSERT_TRUE(text.has_value()) << text.error().message;
    EXPECT_EQ(*text, "a,b\n'x,y','it''s'\n");
}

TEST(CsvTable, QuoteEqualToSeparatorOrLineBreakIsRejected) {
    csv::ParseOptions sameAsSeparator;
    sameAsSeparator.quote = ',';
    EXPECT_EQ(csv::Table::parse("a\n", sameAsSeparator).error().code, csv::ErrorCode::ParseError);

    csv::ParseOptions lineBreak;
    lineBreak.quote = '\n';
    EXPECT_EQ(csv::Table::parse("a\n", lineBreak).error().code, csv::ErrorCode::ParseError);

    auto table = csv::Table::parse("a\nx\n");
    ASSERT_TRUE(table.has_value()) << table.error().message;
    ASSERT_TRUE(table->setCell(0, 0, "x").has_value());
    csv::ParseOptions bad = table->options();
    bad.quote = bad.separator;
    auto invalid = csv::Table::parse("a\nx\n", bad);
    EXPECT_FALSE(invalid.has_value());
}

TEST(CsvTable, UnterminatedQuoteWithCustomQuoteIsParseError) {
    csv::ParseOptions options;
    options.quote = '\'';
    auto table = csv::Table::parse("a\n'open\n", options);
    ASSERT_FALSE(table.has_value());
    EXPECT_EQ(table.error().code, csv::ErrorCode::ParseError);
}

TEST(CsvTable, Utf8ByteOrderMarkIsSkippedWithCustomQuote) {
    csv::ParseOptions options;
    options.quote = '\'';
    auto table = csv::Table::parse("\xEF\xBB\xBF" "a\n'x'\n", options);
    ASSERT_TRUE(table.has_value()) << table.error().message;
    EXPECT_EQ(table->columnNames(), (std::vector<std::string>{"a"}));
    EXPECT_EQ(table->cell(0, 0).value(), "x");
}

TEST(CsvTable, Utf16InputIsRejectedWithCustomQuote) {
    csv::ParseOptions options;
    options.quote = '\'';
    auto table = csv::Table::parse(std::string("\xFF\xFE", 2) + std::string(8, 'x'), options);
    ASSERT_FALSE(table.has_value());
    EXPECT_EQ(table.error().code, csv::ErrorCode::ParseError);
}

// ---------------------------------------------------------------------------
// Loading from a file gives the same table as parsing the same text
// ---------------------------------------------------------------------------

TEST(CsvTableProperty, LoadFromFileMatchesParseOfTheSameText) {
    ScratchFile file("load_matches_parse");
    const std::string text = "name,qty,note\nbolt,4,\"a, b\"\n\"x\"\"y\",2,\n\n  z  ,3,q\r\nlast,1\n";
    for (const bool trim : {false, true}) {
        for (const auto ragged : {csv::RaggedRows::Keep, csv::RaggedRows::Pad}) {
            csv::ParseOptions options;
            options.trimSpaces = trim;
            options.raggedRows = ragged;
            {
                std::ofstream out(file.path(), std::ios::binary);
                out << text;
            }
            auto fromText = csv::Table::parse(text, options);
            auto fromFile = csv::Table::load(file.path(), options);
            ASSERT_EQ(fromText.has_value(), fromFile.has_value()) << "trim=" << trim;
            if (!fromText) {
                EXPECT_EQ(fromText.error().code, fromFile.error().code);
                continue;
            }
            EXPECT_EQ(fromFile->columnNames(), fromText->columnNames());
            ASSERT_EQ(fromFile->rowCount(), fromText->rowCount());
            for (std::size_t r = 0; r < fromText->rowCount(); ++r) {
                EXPECT_EQ(fromFile->row(r).value(), fromText->row(r).value()) << "row " << r << " trim=" << trim;
            }
        }
    }
}

// ---------------------------------------------------------------------------
// Property tests for the quote character
// ---------------------------------------------------------------------------

TEST(CsvTableProperty, RandomTablesSurviveWriteThenParseWithASingleQuote) {
    const std::vector<std::string> alphabet = {"a", "Z", "0", " ", ",", "'", "\n", "\r", ";", "\xC3\xA9", "x y", "\""};
    std::mt19937 rng(777);
    std::uniform_int_distribution<int> cellLength(0, 6);
    std::uniform_int_distribution<std::size_t> pick(0, alphabet.size() - 1);
    std::uniform_int_distribution<int> width(1, 5);
    std::uniform_int_distribution<int> height(0, 20);

    for (int iteration = 0; iteration < 300; ++iteration) {
        csv::Table table;
        csv::ParseOptions options;
        options.quote = '\'';
        table = csv::Table::parse("h0\n", options).value();
        const int columns = width(rng);
        std::vector<std::string> header;
        for (int c = 0; c < columns; ++c) {
            header.push_back("h" + std::to_string(c));
        }
        ASSERT_TRUE(table.setColumnNames(header).has_value());
        std::vector<std::vector<std::string>> expected;
        for (int r = 0; r < height(rng); ++r) {
            std::vector<std::string> cells;
            for (int c = 0; c < columns; ++c) {
                std::string cell;
                const int length = cellLength(rng);
                for (int i = 0; i < length; ++i) {
                    cell += alphabet[pick(rng)];
                }
                cells.push_back(cell);
            }
            expected.push_back(cells);
            table.appendRow(cells);
        }
        auto text = table.toString();
        ASSERT_TRUE(text.has_value()) << "iteration " << iteration << ": " << text.error().message;
        auto back = csv::Table::parse(*text, options);
        ASSERT_TRUE(back.has_value()) << "iteration " << iteration << ": " << back.error().message;
        ASSERT_EQ(back->rowCount(), expected.size()) << "iteration " << iteration;
        for (std::size_t r = 0; r < expected.size(); ++r) {
            ASSERT_EQ(back->row(r).value(), expected[r]) << "iteration " << iteration << ", row " << r;
        }
    }
}

TEST(CsvTableProperty, OwnReaderAgreesWithRapidCsvOnRandomInput) {
    // Oracle: the default reader (rapidcsv) parses T with `"` as quote. The module's own reader parses the
    // same T with `'` as quote, after every `"` is replaced by `'`. The alphabet has no `'`, so the
    // substitution is a bijection on the quote character and both readers must return the same records,
    // or both must fail. Covers trimming on and off.
    const std::vector<std::string> alphabet = {"a", "b", " ", "\t", ",", "\"", "\n", "\r\n", "x y", "\xC3\xA9", "\"\"", "\r", ""};
    std::mt19937 rng(4242);
    std::uniform_int_distribution<int> length(0, 24);
    std::uniform_int_distribution<std::size_t> pick(0, alphabet.size() - 1);

    int agreedRecords = 0;
    int agreedErrors = 0;
    for (int iteration = 0; iteration < 3000; ++iteration) {
        std::string text;
        const int n = length(rng);
        for (int i = 0; i < n; ++i) {
            text += alphabet[pick(rng)];
        }
        std::string swapped = text;
        for (char& c : swapped) {
            if (c == '"') {
                c = '\'';
            }
        }
        for (const bool trim : {false, true}) {
            csv::ParseOptions dflt;
            dflt.hasHeader = false;
            dflt.trimSpaces = trim;
            csv::ParseOptions custom = dflt;
            custom.quote = '\'';

            auto reference = csv::Table::parse(text, dflt);
            auto own = csv::Table::parse(swapped, custom);
            ASSERT_EQ(reference.has_value(), own.has_value())
                << "iteration " << iteration << " trim=" << trim << " input size " << text.size();
            if (!reference) {
                EXPECT_EQ(reference.error().code, own.error().code);
                ++agreedErrors;
                continue;
            }
            ASSERT_EQ(reference->rowCount(), own->rowCount()) << "iteration " << iteration << " trim=" << trim;
            for (std::size_t r = 0; r < reference->rowCount(); ++r) {
                // The values of the second run contain `'` wherever the first contains `"`: map them back.
                auto expectedRow = reference->row(r).value();
                for (auto& cell : expectedRow) {
                    for (char& c : cell) {
                        if (c == '"') {
                            c = '\'';
                        }
                    }
                }
                ASSERT_EQ(own->row(r).value(), expectedRow)
                    << "iteration " << iteration << " trim=" << trim << " row " << r;
            }
            ++agreedRecords;
        }
    }
    // The property is only meaningful if both outcomes occur often enough.
    RecordProperty("agreed_with_records", agreedRecords);
    RecordProperty("agreed_with_errors", agreedErrors);
    EXPECT_GT(agreedRecords, 500);
    EXPECT_GT(agreedErrors, 100);
}
