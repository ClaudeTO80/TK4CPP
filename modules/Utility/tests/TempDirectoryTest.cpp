/**
 * @file TempDirectoryTest.cpp
 * @brief Tests for TempDirectory.hpp: unique creation, removal, keep(), move semantics, no symlink following.
 */
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <set>
#include <thread>
#include <vector>

#include "TK4CPP/Utility/TempDirectory.hpp"

using namespace TK4CPP::Utility;
namespace fs = std::filesystem;

TEST(TempDirectory, CreatesEmptyDirectoryAndRemovesItWithContents)
{
    fs::path p;
    {
        TempDirectory d("optipp-test-");
        p = d.path();
        ASSERT_TRUE(fs::is_directory(p));
        std::ofstream(p / "a.txt") << "x";
        fs::create_directories(p / "sub" / "deeper");
    }
    EXPECT_FALSE(fs::exists(p));
}

TEST(TempDirectory, KeepPreservesDirectory)
{
    fs::path p;
    {
        TempDirectory d;
        p = d.path();
        std::ofstream(p / "failed.txt") << "diagnostics";
        d.keep();
        EXPECT_FALSE(d.removesOnDestroy());
    }
    EXPECT_TRUE(fs::exists(p / "failed.txt"));
    fs::remove_all(p);
}

TEST(TempDirectory, MoveTransfersOwnership)
{
    fs::path p;
    TempDirectory outer("tk4cpp-move-");
    {
        TempDirectory inner;
        p = inner.path();
        outer = std::move(inner);
        EXPECT_TRUE(inner.path().empty());
        EXPECT_EQ(outer.path(), p);
    }
    EXPECT_TRUE(fs::is_directory(p));   // the moved-from object did not remove it
    const fs::path mine = outer.path();
    outer = TempDirectory("tk4cpp-next-");   // the old directory is removed on reassignment
    EXPECT_FALSE(fs::exists(mine));
}

TEST(TempDirectory, ConcurrentOwnersGetDistinctDirectories)
{
    constexpr int threads = 8, perThread = 125;
    std::vector<std::set<std::string>> names(threads);
    std::vector<std::thread> pool;
    for (int t = 0; t < threads; ++t)
        pool.emplace_back([&, t] {
            for (int i = 0; i < perThread; ++i) {
                TempDirectory d("race-");
                names[t].insert(d.path().string());
            }
        });
    for (auto& th : pool) th.join();
    std::set<std::string> all;
    for (const auto& s : names) all.insert(s.begin(), s.end());
    EXPECT_EQ(all.size(), static_cast<std::size_t>(threads * perThread));
}

TEST(TempDirectory, RemovalDoesNotFollowSymlinks)
{
    fs::path outside;
    {
        TempDirectory target;
        outside = target.path();
        target.keep();
    }
    std::ofstream(outside / "keep_me.txt") << "data";
    {
        TempDirectory d;
        std::error_code ec;
        fs::create_directory_symlink(outside, d.path() / "link", ec);
        if (ec) {   // Windows without symlink privilege
            fs::remove_all(outside);
            GTEST_SKIP() << "symbolic links not available: " << ec.message();
        }
    }
    EXPECT_TRUE(fs::exists(outside / "keep_me.txt"));   // target of the link survives
    fs::remove_all(outside);
}
