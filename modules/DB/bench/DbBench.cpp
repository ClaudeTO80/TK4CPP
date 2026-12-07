/**
 * @file DbBench.cpp
 * @brief Benchmark of the insert path: TK4CPP::DB (Soci) against the raw SQLite3 C API, with and without
 *        a single transaction, and with and without reusing one prepared statement.
 * @details Usage: TK4CPP_DB_bench <directory for the benchmark databases>.
 *          Every case inserts kRows rows into a fresh file database, kRuns times; the table reports the
 *          median and the minimum. Row counts are verified after each timed run, outside the timing.
 */
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <format>
#include <iostream>
#include <string>
#include <vector>

#include <sqlite3.h>

#include "TK4CPP/DB/DB.h"
#include "TK4CPP/DB/Query.h"

using namespace TK4CPP::DB;
namespace fs = std::filesystem;

namespace {

constexpr int kRows = 2000;
constexpr int kRuns = 3;

using Clock = std::chrono::steady_clock;

/** @brief Milliseconds elapsed since start. */
double elapsedMs(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

/**
 * @brief Path of a fresh database file, with any previous file removed.
 * @param dir Directory for the benchmark files.
 * @param tag Name of the case.
 * @return The file path.
 */
std::string freshPath(const fs::path& dir, const std::string& tag) {
    fs::path p = dir / (tag + ".db");
    std::error_code ec;
    fs::remove(p, ec);
    fs::remove(fs::path(p.string() + "-journal"), ec);
    return p.string();
}

/** @brief Aborts the benchmark with a message. */
[[noreturn]] void fatal(const std::string& message) {
    std::cerr << "benchmark error: " << message << '\n';
    std::exit(1);
}

/**
 * @brief Inserts kRows rows through the TK4CPP::DB builder API.
 * @param path          Database file.
 * @param inTransaction Whether all inserts share one transaction.
 * @return Elapsed milliseconds of the insert loop only.
 */
double runApi(const std::string& path, bool inTransaction) {
    auto conn = connect({"sqlite3", "db=" + path});
    if (!conn) {
        fatal("connect: " + conn.error().message);
    }
    IConnection& db = **conn;
    if (!db.execute("CREATE TABLE t (id INTEGER, name TEXT, score REAL)")) {
        fatal("create table");
    }
    Table t{"t"};

    auto start = Clock::now();
    if (inTransaction && !db.beginTransaction()) {
        fatal("begin");
    }
    for (int i = 0; i < kRows; ++i) {
        auto r = execute(db, t.insert().set("id", i).set("name", "row").set("score", i * 0.5));
        if (!r) {
            fatal("insert: " + r.error().message);
        }
    }
    if (inTransaction && !db.commit()) {
        fatal("commit");
    }
    double ms = elapsedMs(start);

    auto rows = query(db, t.select());
    if (!rows || rows->rows.size() != static_cast<std::size_t>(kRows)) {
        fatal("row count mismatch (API)");
    }
    return ms;
}

/**
 * @brief Inserts kRows rows through the raw SQLite3 C API.
 * @param path          Database file.
 * @param inTransaction Whether all inserts share one transaction.
 * @param prepareOnce   Prepare the statement once and reset it, instead of preparing for each row.
 * @return Elapsed milliseconds of the insert loop only.
 */
double runRaw(const std::string& path, bool inTransaction, bool prepareOnce) {
    sqlite3* db = nullptr;
    if (sqlite3_open(path.c_str(), &db) != SQLITE_OK) {
        fatal("sqlite3_open");
    }
    if (sqlite3_exec(db, "CREATE TABLE t (id INTEGER, name TEXT, score REAL)", nullptr, nullptr, nullptr) != SQLITE_OK) {
        fatal("create table (raw)");
    }
    const char* sql = "INSERT INTO t (id, name, score) VALUES (?1, ?2, ?3)";

    auto start = Clock::now();
    if (inTransaction && sqlite3_exec(db, "BEGIN", nullptr, nullptr, nullptr) != SQLITE_OK) {
        fatal("begin (raw)");
    }
    sqlite3_stmt* st = nullptr;
    if (prepareOnce && sqlite3_prepare_v2(db, sql, -1, &st, nullptr) != SQLITE_OK) {
        fatal("prepare (raw)");
    }
    for (int i = 0; i < kRows; ++i) {
        if (!prepareOnce && sqlite3_prepare_v2(db, sql, -1, &st, nullptr) != SQLITE_OK) {
            fatal("prepare per row (raw)");
        }
        sqlite3_bind_int64(st, 1, i);
        sqlite3_bind_text(st, 2, "row", -1, SQLITE_STATIC);
        sqlite3_bind_double(st, 3, i * 0.5);
        if (sqlite3_step(st) != SQLITE_DONE) {
            fatal("step (raw)");
        }
        if (prepareOnce) {
            sqlite3_reset(st);
        } else {
            sqlite3_finalize(st);
            st = nullptr;
        }
    }
    if (prepareOnce) {
        sqlite3_finalize(st);
    }
    if (inTransaction && sqlite3_exec(db, "COMMIT", nullptr, nullptr, nullptr) != SQLITE_OK) {
        fatal("commit (raw)");
    }
    double ms = elapsedMs(start);

    sqlite3_stmt* count = nullptr;
    sqlite3_prepare_v2(db, "SELECT COUNT(*) FROM t", -1, &count, nullptr);
    if (sqlite3_step(count) != SQLITE_ROW || sqlite3_column_int64(count, 0) != kRows) {
        fatal("row count mismatch (raw)");
    }
    sqlite3_finalize(count);
    sqlite3_close(db);
    return ms;
}

/** @brief One benchmark case: its name and the timing function. */
struct Case {
    std::string name;
    std::string tag;
    double (*run)(const std::string&, bool, bool);
    bool inTransaction;
    bool prepareOnce;
};

/** @brief Adapter so that the API cases use the same signature as the raw ones. */
double apiCase(const std::string& path, bool inTransaction, bool /*prepareOnce*/) {
    return runApi(path, inTransaction);
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::cerr << "usage: " << argv[0] << " <directory for benchmark databases>\n";
        return 2;
    }
    const fs::path dir = argv[1];
    fs::create_directories(dir);

    const std::vector<Case> cases = {
        {"TK4CPP::DB, autocommit (prepare per call)",       "api_auto",    apiCase, false, false},
        {"TK4CPP::DB, one transaction (prepare per call)",  "api_tx",      apiCase, true,  false},
        {"raw SQLite, autocommit (prepare per row)",        "raw_auto",    runRaw,  false, false},
        {"raw SQLite, one transaction (prepare per row)",   "raw_tx",      runRaw,  true,  false},
        {"raw SQLite, one transaction (prepare once)",      "raw_tx_once", runRaw,  true,  true},
        {"raw SQLite, autocommit (prepare once)",           "raw_auto_once", runRaw, false, true},
    };

    std::cout << std::format("rows per run: {}, runs per case: {}\n\n", kRows, kRuns);
    std::cout << "| Case | median ms | min ms | median rows/s |\n|---|---:|---:|---:|\n";

    for (const auto& c : cases) {
        std::vector<double> times;
        for (int r = 0; r < kRuns; ++r) {
            times.push_back(c.run(freshPath(dir, c.tag), c.inTransaction, c.prepareOnce));
        }
        std::sort(times.begin(), times.end());
        const double median = times[times.size() / 2];
        const double best = times.front();
        std::cout << std::format("| {} | {:.1f} | {:.1f} | {:.0f} |\n",
                                 c.name, median, best, kRows / (median / 1000.0));
        std::cout.flush();
    }
    return 0;
}
