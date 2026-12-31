/**
 * @file DynLibTest.cpp
 * @brief GoogleTest cases for TK4CPP::DynLib.
 * @details The plugin path is given at build time through TK4CPP_DYNLIB_TEST_PLUGIN (see CMakeLists.txt).
 */
#include <gtest/gtest.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>

#include "TK4CPP/DynLib/DynLib.h"

namespace fs = std::filesystem;
using namespace TK4CPP::DynLib;

namespace {

using AddFn = int(*)(int, int);
constexpr const char* kAddSymbol = "tk4cpp_dynlib_test_add";

fs::path pluginPath() {
    return fs::path(TK4CPP_DYNLIB_TEST_PLUGIN);
}

/// Writes a file that is not a shared library and removes it on destruction.
class TextFile {
public:
    TextFile() {
        m_path = fs::temp_directory_path() / ("tk4cpp-dynlib-text-" + std::to_string(reinterpret_cast<std::uintptr_t>(this)));
        std::ofstream out(m_path);
        out << "this is not a shared library\n";
    }
    ~TextFile() {
        std::error_code ec;
        fs::remove(m_path, ec);
    }
    const fs::path& path() const { return m_path; }
private:
    fs::path m_path;
};

} // namespace

TEST(DynLibTest, SuffixIsPlatformSpecific) {
    const auto s = suffix();
    ASSERT_FALSE(s.empty());
    EXPECT_EQ(s.front(), '.');
}

TEST(DynLibTest, ToStringNamesEveryCode) {
    EXPECT_EQ(toString(ErrorCode::InvalidArgument), "invalid argument");
    EXPECT_EQ(toString(ErrorCode::LoadFailed), "load failed");
    EXPECT_EQ(toString(ErrorCode::SymbolNotFound), "symbol not found");
}

TEST(DynLibTest, OpenEmptyPathIsInvalidArgument) {
    auto lib = open(fs::path());
    ASSERT_FALSE(lib.has_value());
    EXPECT_EQ(lib.error().code, ErrorCode::InvalidArgument);
}

TEST(DynLibTest, OpenMissingFileFailsWithPathInMessage) {
    const fs::path missing = fs::temp_directory_path() / "tk4cpp-dynlib-does-not-exist.so";
    auto lib = open(missing);
    ASSERT_FALSE(lib.has_value());
    EXPECT_EQ(lib.error().code, ErrorCode::LoadFailed);
    EXPECT_NE(lib.error().message.find(missing.string()), std::string::npos) << lib.error().message;
}

TEST(DynLibTest, OpenTextFileFailsWithLoadFailed) {
    const TextFile text;
    auto lib = open(text.path());
    ASSERT_FALSE(lib.has_value());
    EXPECT_EQ(lib.error().code, ErrorCode::LoadFailed);
}

TEST(DynLibTest, DefaultConstructedLibraryIsNotOpen) {
    Library lib;
    EXPECT_FALSE(lib.isOpen());
    EXPECT_TRUE(lib.path().empty());
    EXPECT_FALSE(lib.hasSymbol(kAddSymbol));
    auto symbol = lib.symbol(kAddSymbol);
    ASSERT_FALSE(symbol.has_value());
    EXPECT_EQ(symbol.error().code, ErrorCode::LoadFailed);
}

TEST(DynLibTest, OpenPluginAndCallResolvedSymbol) {
    auto opened = open(pluginPath());
    ASSERT_TRUE(opened.has_value()) << opened.error().message;
    Library& lib = *opened;

    EXPECT_TRUE(lib.isOpen());
    EXPECT_EQ(lib.path(), pluginPath());

    auto add = lib.symbolAs<int(int, int)>(kAddSymbol);
    ASSERT_TRUE(add.has_value()) << add.error().message;
    EXPECT_EQ((*add)(2, 3), 5);
}

TEST(DynLibTest, HasSymbolReportsPresence) {
    auto opened = open(pluginPath());
    ASSERT_TRUE(opened.has_value()) << opened.error().message;
    EXPECT_TRUE(opened->hasSymbol(kAddSymbol));
    EXPECT_FALSE(opened->hasSymbol("tk4cpp_dynlib_no_such_symbol"));
}

TEST(DynLibTest, MissingSymbolIsSymbolNotFound) {
    auto opened = open(pluginPath());
    ASSERT_TRUE(opened.has_value()) << opened.error().message;
    auto symbol = opened->symbol("tk4cpp_dynlib_no_such_symbol");
    ASSERT_FALSE(symbol.has_value());
    EXPECT_EQ(symbol.error().code, ErrorCode::SymbolNotFound);
    EXPECT_NE(symbol.error().message.find("tk4cpp_dynlib_no_such_symbol"), std::string::npos);
}

TEST(DynLibTest, EmptySymbolNameIsInvalidArgument) {
    auto opened = open(pluginPath());
    ASSERT_TRUE(opened.has_value()) << opened.error().message;
    auto symbol = opened->symbol("");
    ASSERT_FALSE(symbol.has_value());
    EXPECT_EQ(symbol.error().code, ErrorCode::InvalidArgument);
    EXPECT_FALSE(opened->hasSymbol(""));
}

TEST(DynLibTest, LazyBindingOpensPlugin) {
    auto opened = open(pluginPath(), Binding::Lazy);
    ASSERT_TRUE(opened.has_value()) << opened.error().message;
    auto add = opened->symbolAs<int(int, int)>(kAddSymbol);
    ASSERT_TRUE(add.has_value()) << add.error().message;
    EXPECT_EQ((*add)(40, 2), 42);
}

TEST(DynLibTest, MoveConstructionTransfersOwnership) {
    auto opened = open(pluginPath());
    ASSERT_TRUE(opened.has_value()) << opened.error().message;

    Library moved(std::move(*opened));
    EXPECT_TRUE(moved.isOpen());
    EXPECT_EQ(moved.path(), pluginPath());
    EXPECT_TRUE(moved.hasSymbol(kAddSymbol));

    EXPECT_FALSE(opened->isOpen());
    EXPECT_TRUE(opened->path().empty());
}

TEST(DynLibTest, MoveAssignmentReplacesAndTransfersOwnership) {
    auto first = open(pluginPath());
    auto second = open(pluginPath(), Binding::Lazy);
    ASSERT_TRUE(first.has_value()) << first.error().message;
    ASSERT_TRUE(second.has_value()) << second.error().message;

    Library target;
    target = std::move(*first);
    EXPECT_TRUE(target.isOpen());
    EXPECT_FALSE(first->isOpen());

    // Assigning over an open library unloads the old handle and keeps the new one usable.
    target = std::move(*second);
    EXPECT_TRUE(target.isOpen());
    EXPECT_FALSE(second->isOpen());
    auto add = target.symbolAs<int(int, int)>(kAddSymbol);
    ASSERT_TRUE(add.has_value()) << add.error().message;
    EXPECT_EQ((*add)(1, 1), 2);
}

TEST(DynLibTest, SelfMoveAssignmentKeepsLibraryOpen) {
    auto opened = open(pluginPath());
    ASSERT_TRUE(opened.has_value()) << opened.error().message;
    Library& alias = *opened;
    *opened = std::move(alias);
    EXPECT_TRUE(opened->isOpen());
    EXPECT_TRUE(opened->hasSymbol(kAddSymbol));
}

TEST(DynLibTest, OpeningTheSamePluginTwiceGivesIndependentHandles) {
    auto a = open(pluginPath());
    auto b = open(pluginPath());
    ASSERT_TRUE(a.has_value()) << a.error().message;
    ASSERT_TRUE(b.has_value()) << b.error().message;
    a = std::unexpected(Error{ErrorCode::LoadFailed, "unused"});  // assigning an error releases the first handle
    EXPECT_TRUE(b->hasSymbol(kAddSymbol));
}
