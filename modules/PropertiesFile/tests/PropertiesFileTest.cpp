/**
 * @file PropertiesFileTest.cpp
 * @brief GoogleTest cases for TK4CPP::PropertiesFile::Document and its error codes.
 */
#include <gtest/gtest.h>

#include "TK4CPP/PropertiesFile/Document.h"

#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <string_view>
#include <vector>

using namespace TK4CPP::PropertiesFile;

namespace {

/// Parse text that must be valid; a failure is reported and an empty document is returned.
Document parseOk(std::string_view text) {
    auto parsed = Document::parse(text);
    EXPECT_TRUE(parsed.has_value()) << (parsed ? std::string{} : parsed.error().message);
    return parsed ? std::move(*parsed) : Document{};
}

/// Temporary directory removed when the guard goes out of scope.
struct TempDir {
    std::filesystem::path path;

    TempDir() {
        path = std::filesystem::temp_directory_path() /
               ("tk4cpp_props_" + std::to_string(std::random_device{}()));
        std::filesystem::create_directories(path);
    }
    ~TempDir() {
        std::error_code ignored;
        std::filesystem::remove_all(path, ignored);
    }
};

} // namespace

// ================================================================
//  Error codes
// ================================================================

TEST(ErrorCodes, ToStringNamesEveryCode) {
    EXPECT_EQ(toString(ErrorCode::IoError), "IoError");
    EXPECT_EQ(toString(ErrorCode::ParseError), "ParseError");
    EXPECT_EQ(toString(ErrorCode::InvalidKey), "InvalidKey");
    EXPECT_EQ(toString(ErrorCode::KeyNotFound), "KeyNotFound");
    EXPECT_EQ(toString(ErrorCode::ConversionError), "ConversionError");
}

// ================================================================
//  Parsing
// ================================================================

TEST(Parse, AcceptsEveryKeyValueSeparatorStyle) {
    const Document d = parseOk("a=1\nb:2\nc 3\nd   =   4\ne\n");
    EXPECT_EQ(d.getOr("a", "<missing>"), "1");
    EXPECT_EQ(d.getOr("b", "<missing>"), "2");
    EXPECT_EQ(d.getOr("c", "<missing>"), "3");
    EXPECT_EQ(d.getOr("d", "<missing>"), "4");
    EXPECT_EQ(d.getOr("e", "<missing>"), "");
    EXPECT_EQ(d.size(), 5u);
}

TEST(Parse, ValueKeepsLaterSeparators) {
    const Document d = parseOk("url=http://host/x?a=b:c\n");
    EXPECT_EQ(d.getOr("url", "<missing>"), "http://host/x?a=b:c");
}

TEST(Parse, CommentsAndBlankLinesAreSkippedAndRoundTripExactly) {
    const std::string text = "# header\n\n   ! indented bang comment\nk=v\n\n";
    const Document d = parseOk(text);
    EXPECT_EQ(d.size(), 1u);
    EXPECT_EQ(d.getOr("k", "<missing>"), "v");
    EXPECT_EQ(d.serialize(), text);
}

TEST(Parse, ContinuationJoinsLinesAndDropsLeadingWhitespace) {
    const Document d = parseOk("msg=first \\\n     second\n");
    EXPECT_EQ(d.getOr("msg", "<missing>"), "first second");
}

TEST(Parse, LoneBackslashAtEndOfFileIsDropped) {
    // As in java.util.Properties: a continuation marker with no next line is simply removed.
    const Document d = parseOk("k=ends\\");
    EXPECT_EQ(d.getOr("k", "<missing>"), "ends");
}

TEST(Parse, EvenBackslashesDoNotContinue) {
    const Document d = parseOk("p=c:\\\\\nq=2\n");
    EXPECT_EQ(d.getOr("p", "<missing>"), "c:\\");
    EXPECT_EQ(d.getOr("q", "<missing>"), "2");
}

TEST(Parse, DecodesSimpleEscapesAndUnicode) {
    const Document d = parseOk("k=\\t\\n\\r\\f\\\\\\u0041\\u00e9\n");
    EXPECT_EQ(d.getOr("k", "<missing>"), std::string("\t\n\r\f\\A") + "\xC3\xA9");
}

TEST(Parse, CombinesSurrogatePairIntoOneCodePoint) {
    const Document d = parseOk("e=\\uD83D\\uDE00\n");
    EXPECT_EQ(d.getOr("e", "<missing>"), "\xF0\x9F\x98\x80");
}

TEST(Parse, EscapedSeparatorsAndSpacesBelongToTheKey) {
    const Document d = parseOk("my\\:key\\=x=1\na\\ b=2\n");
    EXPECT_EQ(d.getOr("my:key=x", "<missing>"), "1");
    EXPECT_EQ(d.getOr("a b", "<missing>"), "2");
}

TEST(Parse, RejectsMalformedInputWithParseError) {
    const char* cases[] = {"k=\\u12G4", "k=\\uD83D", "k=\\uDE00", "k=\\uD83D\\u0041"};
    for (const char* text : cases) {
        const auto parsed = Document::parse(text);
        ASSERT_FALSE(parsed.has_value()) << text;
        EXPECT_EQ(parsed.error().code, ErrorCode::ParseError) << text;
    }
}

TEST(Parse, ParseErrorNamesTheLine) {
    const auto parsed = Document::parse("ok=1\n=value\n");
    ASSERT_FALSE(parsed.has_value());
    EXPECT_EQ(parsed.error().code, ErrorCode::ParseError);
    EXPECT_NE(parsed.error().message.find("line 2"), std::string::npos) << parsed.error().message;
}

TEST(Parse, DuplicateKeysLastWinsAndAreListedOnce) {
    const Document d = parseOk("k=1\nother=x\nk=2\n");
    EXPECT_EQ(d.getOr("k", "<missing>"), "2");
    EXPECT_EQ(d.size(), 2u);
    const std::vector<std::string> expected{"other", "k"};
    EXPECT_EQ(d.keys(), expected);
}

TEST(Parse, IgnoresUtf8ByteOrderMarkAndKeepsCrLfLineEndings) {
    // The BOM is split from the text: "\xBFa" would be read as the hex escape \xBFA.
    const Document d = parseOk("\xEF\xBB\xBF" "a=1\r\nb=2\r\n");
    EXPECT_EQ(d.getOr("a", "<missing>"), "1");

    Document edited = d;
    ASSERT_TRUE(edited.set("c", "3").has_value());
    EXPECT_EQ(edited.serialize(), "a=1\r\nb=2\r\nc=3\r\n");
}

// ================================================================
//  Editing and layout preservation
// ================================================================

TEST(Edit, ChangedValueKeepsItsPositionAndTheComments) {
    Document d = parseOk("# c\na=1\nb=2\n");
    ASSERT_TRUE(d.set("a", "9").has_value());
    EXPECT_EQ(d.serialize(), "# c\na=9\nb=2\n");
}

TEST(Edit, NewKeyIsAppendedAtTheEnd) {
    Document d = parseOk("a=1\n");
    ASSERT_TRUE(d.set("z", "last").has_value());
    EXPECT_EQ(d.serialize(), "a=1\nz=last\n");
}

TEST(Edit, FileWithoutFinalLineBreakGetsOneBeforeAnAppend) {
    Document d = parseOk("a=1");
    EXPECT_EQ(d.serialize(), "a=1");
    ASSERT_TRUE(d.set("b", "2").has_value());
    EXPECT_EQ(d.serialize(), "a=1\nb=2\n");
}

TEST(Edit, RemoveDropsTheEntryAndItsContinuationLines) {
    Document d = parseOk("x=1\nlong=a\\\n  b\ny=2\n");
    EXPECT_TRUE(d.remove("long"));
    EXPECT_FALSE(d.contains("long"));
    EXPECT_EQ(d.serialize(), "x=1\ny=2\n");
}

TEST(Edit, RemoveOfMissingKeyReturnsFalse) {
    Document d = parseOk("x=1\n");
    EXPECT_FALSE(d.remove("nope"));
    EXPECT_EQ(d.serialize(), "x=1\n");
}

TEST(Edit, SetOnDuplicateKeyChangesTheLastOccurrence) {
    Document d = parseOk("k=1\nk=2\n");
    ASSERT_TRUE(d.set("k", "3").has_value());
    EXPECT_EQ(d.getOr("k", "<missing>"), "3");
    EXPECT_EQ(d.serialize(), "k=1\nk=3\n");
}

TEST(Edit, RemoveDeletesEveryOccurrenceOfAKey) {
    Document d = parseOk("k=1\nk=2\nq=3\n");
    EXPECT_TRUE(d.remove("k"));
    EXPECT_EQ(d.serialize(), "q=3\n");
}

TEST(Edit, ValueWithSpecialCharactersRoundTrips) {
    const std::string value = " lead\tand\nnewline \\back \r\f end ";
    Document d = parseOk("# keep\n");
    ASSERT_TRUE(d.set("k", value).has_value());

    const Document again = parseOk(d.serialize());
    EXPECT_EQ(again.getOr("k", "<missing>"), value);
    EXPECT_EQ(again.serialize(), d.serialize());
}

TEST(Edit, KeysWithSpecialCharactersRoundTrip) {
    Document d;
    ASSERT_TRUE(d.set("#hash", "1").has_value());
    ASSERT_TRUE(d.set("bang!", "2").has_value());
    ASSERT_TRUE(d.set("a b=c:d", "3").has_value());

    const Document again = parseOk(d.serialize());
    EXPECT_EQ(again.getOr("#hash", "<missing>"), "1");
    EXPECT_EQ(again.getOr("bang!", "<missing>"), "2");
    EXPECT_EQ(again.getOr("a b=c:d", "<missing>"), "3");
    EXPECT_EQ(again.size(), 3u);
}

TEST(Edit, EmptyKeyIsRejectedWithInvalidKey) {
    Document d;
    const auto result = d.set("", "x");
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, ErrorCode::InvalidKey);
    EXPECT_TRUE(d.empty());
}

TEST(Edit, MergeHonoursTheOverwriteFlag) {
    Document base = parseOk("a=1\nb=2\n");
    const Document other = parseOk("a=9\nc=3\n");

    Document keep = base;
    keep.merge(other, false);
    EXPECT_EQ(keep.getOr("a", "<missing>"), "1");
    EXPECT_EQ(keep.getOr("c", "<missing>"), "3");

    Document replace = base;
    replace.merge(other, true);
    EXPECT_EQ(replace.getOr("a", "<missing>"), "9");
    EXPECT_EQ(replace.getOr("b", "<missing>"), "2");
    EXPECT_EQ(replace.getOr("c", "<missing>"), "3");
}

TEST(Edit, ClearEmptiesTheDocument) {
    Document d = parseOk("# c\na=1\n");
    d.clear();
    EXPECT_TRUE(d.empty());
    EXPECT_EQ(d.serialize(), "");
}

// ================================================================
//  Typed access
// ================================================================

TEST(Typed, ConvertsNumbersBooleansAndStrings) {
    const Document d = parseOk("i=42\nd=2.5\nb=Yes\nf=off\ns=text\n");

    const auto i = d.as<int>("i");
    ASSERT_TRUE(i.has_value());
    EXPECT_EQ(*i, 42);

    const auto x = d.as<double>("d");
    ASSERT_TRUE(x.has_value());
    EXPECT_DOUBLE_EQ(*x, 2.5);

    const auto b = d.as<bool>("b");
    ASSERT_TRUE(b.has_value());
    EXPECT_TRUE(*b);

    const auto f = d.as<bool>("f");
    ASSERT_TRUE(f.has_value());
    EXPECT_FALSE(*f);

    const auto s = d.as<std::string>("s");
    ASSERT_TRUE(s.has_value());
    EXPECT_EQ(*s, "text");
}

TEST(Typed, ReportsConversionErrorAndMissingKey) {
    const Document d = parseOk("bad=4x\nflag=maybe\n");

    const auto number = d.as<int>("bad");
    ASSERT_FALSE(number.has_value());
    EXPECT_EQ(number.error().code, ErrorCode::ConversionError);

    const auto flag = d.as<bool>("flag");
    ASSERT_FALSE(flag.has_value());
    EXPECT_EQ(flag.error().code, ErrorCode::ConversionError);

    const auto missing = d.as<int>("missing");
    ASSERT_FALSE(missing.has_value());
    EXPECT_EQ(missing.error().code, ErrorCode::KeyNotFound);
}

TEST(Typed, GetReturnsNulloptForAbsentKey) {
    const Document d = parseOk("a=1\n");
    EXPECT_FALSE(d.get("b").has_value());
    EXPECT_TRUE(d.contains("a"));
    EXPECT_FALSE(d.contains("b"));
}

// ================================================================
//  File input and output
// ================================================================

TEST(File, SaveThenLoadReturnsTheSameDocument) {
    TempDir dir;
    const auto file = dir.path / "app.properties";

    Document d = parseOk("# settings\nname = Claudio\n");
    ASSERT_TRUE(d.set("path", "C:\\data\\x").has_value());
    ASSERT_TRUE(d.save(file).has_value());
    EXPECT_TRUE(std::filesystem::exists(file));
    EXPECT_FALSE(std::filesystem::exists(dir.path / "app.properties.tmp"));

    const auto loaded = Document::load(file);
    ASSERT_TRUE(loaded.has_value());
    EXPECT_EQ(loaded->getOr("name", "<missing>"), "Claudio");
    EXPECT_EQ(loaded->getOr("path", "<missing>"), "C:\\data\\x");
    EXPECT_EQ(loaded->serialize(), d.serialize());
}

TEST(File, SaveReplacesAnExistingFile) {
    TempDir dir;
    const auto file = dir.path / "replace.properties";

    ASSERT_TRUE(parseOk("old=1\n").save(file).has_value());
    ASSERT_TRUE(parseOk("new=2\n").save(file).has_value());

    const auto loaded = Document::load(file);
    ASSERT_TRUE(loaded.has_value());
    EXPECT_FALSE(loaded->contains("old"));
    EXPECT_EQ(loaded->getOr("new", "<missing>"), "2");
}

TEST(File, LoadOfMissingFileIsIoError) {
    TempDir dir;
    const auto loaded = Document::load(dir.path / "absent.properties");
    ASSERT_FALSE(loaded.has_value());
    EXPECT_EQ(loaded.error().code, ErrorCode::IoError);
}

TEST(File, SaveIntoMissingDirectoryIsIoError) {
    TempDir dir;
    const auto saved = parseOk("a=1\n").save(dir.path / "no-such-dir" / "x.properties");
    ASSERT_FALSE(saved.has_value());
    EXPECT_EQ(saved.error().code, ErrorCode::IoError);
}

TEST(File, LoadReportsParseErrorWithFileName) {
    TempDir dir;
    const auto file = dir.path / "broken.properties";
    {
        std::ofstream out(file, std::ios::binary);
        out << "ok=1\n=bad\n";
    }
    const auto loaded = Document::load(file);
    ASSERT_FALSE(loaded.has_value());
    EXPECT_EQ(loaded.error().code, ErrorCode::ParseError);
    EXPECT_NE(loaded.error().message.find("broken.properties"), std::string::npos);
}
