/**
 * @file DbRecordTest.cpp
 * @brief GoogleTest suite for Record, toRecords() and Insert::values().
 */
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include <gtest/gtest.h>

#include "TK4CPP/DB/DB.h"
#include "TK4CPP/DB/Record.h"

namespace DB = TK4CPP::DB;
using DB::ErrorCode;
using DB::Record;

namespace {

/** @brief Opens a private in-memory database. */
std::unique_ptr<DB::IConnection> openMemory() {
    auto conn = DB::connect({"sqlite3", "db=:memory:"});
    EXPECT_TRUE(conn.has_value());
    return conn.has_value() ? std::move(*conn) : nullptr;
}

/** @brief A user type mapped to and from a Record by hand. */
struct User {
    std::int64_t id{};
    std::string name;
    std::optional<double> score;
    DB::Blob avatar;

    Record toRecord() const {
        Record r;
        r.set("id", id).set("name", name).set("score", score).set("avatar", avatar);
        return r;
    }

    static DB::Result<User> fromRecord(const Record& r) {
        auto i = r.get<std::int64_t>("id");
        if (!i) { return std::unexpected(i.error()); }
        auto n = r.get<std::string>("name");
        if (!n) { return std::unexpected(n.error()); }
        auto s = r.get<std::optional<double>>("score");
        if (!s) { return std::unexpected(s.error()); }
        auto a = r.get<DB::Blob>("avatar");
        if (!a) { return std::unexpected(a.error()); }
        return User{*i, *n, *s, *a};
    }
};

} // namespace

TEST(DbRecord, SetAndGetRoundTripEveryType) {
    Record r;
    r.set("i", std::int64_t{-42}).set("d", 2.5).set("s", std::string{"txt"}).set("b", DB::Blob{std::byte{0}, std::byte{0xff}});
    EXPECT_EQ(r.size(), 4u);
    EXPECT_EQ(r.get<std::int64_t>("i").value(), -42);
    EXPECT_DOUBLE_EQ(r.get<double>("d").value(), 2.5);
    EXPECT_EQ(r.get<std::string>("s").value(), "txt");
    EXPECT_EQ(r.get<DB::Blob>("b").value().size(), 2u);
}

TEST(DbRecord, SetReplacesAnExistingColumn) {
    Record r;
    r.set("x", std::int64_t{1}).set("x", std::int64_t{2});
    EXPECT_EQ(r.size(), 1u);
    EXPECT_EQ(r.get<std::int64_t>("x").value(), 2);
}

TEST(DbRecord, IntegerTypesAndBoolAreStoredAsIntegers) {
    Record r;
    r.set("i32", std::int32_t{-7}).set("u8", std::uint8_t{200}).set("flag", true);
    EXPECT_EQ(r.get<std::int32_t>("i32").value(), -7);
    EXPECT_EQ(r.get<std::uint8_t>("u8").value(), 200);
    EXPECT_TRUE(r.get<bool>("flag").value());
}

TEST(DbRecord, OptionalEmptyIsNullAndIsReadBackAsNullopt) {
    Record r;
    r.set("score", std::optional<double>{});
    EXPECT_TRUE(std::holds_alternative<std::monostate>(r.value(0)));
    auto back = r.get<std::optional<double>>("score");
    ASSERT_TRUE(back.has_value());
    EXPECT_FALSE(back->has_value());
}

TEST(DbRecord, NullInANonOptionalTypeIsAnError) {
    Record r;
    r.set("score", std::optional<double>{});
    auto d = r.get<double>("score");
    ASSERT_FALSE(d.has_value());
    EXPECT_EQ(d.error().code, ErrorCode::InvalidArgument);
}

TEST(DbRecord, TypeMismatchIsAnErrorNotAConversion) {
    Record r;
    r.set("name", std::string{"Ann"}).set("d", 1.5);
    EXPECT_FALSE(r.get<std::int64_t>("name").has_value());
    EXPECT_FALSE(r.get<std::string>("d").has_value());
    // a double is never truncated into an integer
    EXPECT_FALSE(r.get<std::int64_t>("d").has_value());
}

TEST(DbRecord, IntegerIsAcceptedWhereADoubleIsAsked) {
    Record r;
    r.set("n", std::int64_t{3});
    auto d = r.get<double>("n");
    ASSERT_TRUE(d.has_value());
    EXPECT_DOUBLE_EQ(*d, 3.0);
}

TEST(DbRecord, OutOfRangeIntegerIsAnError) {
    Record r;
    r.set("big", std::int64_t{300});
    auto small = r.get<std::uint8_t>("big");
    ASSERT_FALSE(small.has_value());
    EXPECT_NE(small.error().message.find("out of range"), std::string::npos) << small.error().message;
}

TEST(DbRecord, MissingColumnIsAnError) {
    Record r;
    r.set("a", std::int64_t{1});
    EXPECT_FALSE(r.has("b"));
    auto b = r.get<std::int64_t>("b");
    ASSERT_FALSE(b.has_value());
    EXPECT_EQ(b.error().code, ErrorCode::InvalidArgument);
}

TEST(DbRecord, ToParamsMapsEveryColumn) {
    Record r;
    r.set("id", std::int64_t{5}).set("name", std::string{"x"}).set("s", std::optional<double>{});
    const DB::Params p = r.toParams();
    ASSERT_EQ(p.size(), 3u);
    EXPECT_EQ(std::get<std::int64_t>(p.at("id")), 5);
    EXPECT_EQ(std::get<std::string>(p.at("name")), "x");
    EXPECT_TRUE(std::holds_alternative<std::monostate>(p.at("s")));
}

TEST(DbRecord, CopyDoesNotSeeLaterColumnChanges) {
    Record a;
    a.set("x", std::int64_t{1});
    Record b = a;
    b.set("y", std::int64_t{2});
    EXPECT_EQ(a.size(), 1u);
    EXPECT_FALSE(a.has("y"));
    EXPECT_EQ(b.size(), 2u);
}

TEST(DbRecord, ToRecordsSharesOneColumnListAcrossRows) {
    DB::ResultSet rs;
    rs.columns = {"id", "name"};
    rs.rows = {{std::int64_t{1}, std::string{"a"}}, {std::int64_t{2}, std::string{"b"}}};
    auto records = DB::toRecords(rs);
    ASSERT_EQ(records.size(), 2u);
    EXPECT_EQ(&records[0].columns(), &records[1].columns());  // one list, not one per row
    EXPECT_EQ(records[1].get<std::string>("name").value(), "b");
}

TEST(DbRecord, UserTypeRoundTripsThroughTheDatabase) {
    auto conn = openMemory();
    ASSERT_NE(conn, nullptr);
    ASSERT_TRUE(conn->execute("CREATE TABLE users (id INTEGER, name TEXT, score REAL, avatar BLOB)").has_value());

    const User ann{1, "Ann", 4.5, DB::Blob{std::byte{0x01}, std::byte{0x00}}};
    const User bob{2, "Bob", std::nullopt, DB::Blob{}};
    ASSERT_TRUE(DB::execute(*conn, DB::Table{"users"}.insert().values(ann.toRecord())).has_value());
    ASSERT_TRUE(DB::execute(*conn, DB::Table{"users"}.insert().values(bob.toRecord())).has_value());

    auto rs = conn->query("SELECT id, name, score, avatar FROM users ORDER BY id");
    ASSERT_TRUE(rs.has_value());
    auto records = DB::toRecords(*rs);
    ASSERT_EQ(records.size(), 2u);

    auto a = User::fromRecord(records[0]);
    ASSERT_TRUE(a.has_value());
    EXPECT_EQ(a->name, "Ann");
    EXPECT_EQ(a->score, std::optional<double>{4.5});
    EXPECT_EQ(a->avatar, ann.avatar);

    auto b = User::fromRecord(records[1]);
    ASSERT_TRUE(b.has_value());
    EXPECT_EQ(b->name, "Bob");
    EXPECT_FALSE(b->score.has_value());
    EXPECT_TRUE(b->avatar.empty());
}

TEST(DbRecord, InsertValuesAndQueryWithNamedParameters) {
    auto conn = openMemory();
    ASSERT_NE(conn, nullptr);
    ASSERT_TRUE(conn->execute("CREATE TABLE t (id INTEGER, name TEXT)").has_value());
    Record r;
    r.set("id", std::int64_t{9}).set("name", std::string{"nine"});
    ASSERT_TRUE(DB::execute(*conn, DB::Table{"t"}.insert().values(r)).has_value());
    // only :id is used by the SQL, and an unused parameter is an error
    auto rs = conn->query("SELECT name FROM t WHERE id = :id", {{"id", std::int64_t{9}}});
    ASSERT_TRUE(rs.has_value());
    ASSERT_EQ(rs->rows.size(), 1u);
    EXPECT_EQ(std::get<std::string>(rs->rows[0][0]), "nine");
}

TEST(DbRecord, EmptyRecordInsertIsAnError) {
    auto conn = openMemory();
    ASSERT_NE(conn, nullptr);
    ASSERT_TRUE(conn->execute("CREATE TABLE t (id INTEGER)").has_value());
    auto r = DB::execute(*conn, DB::Table{"t"}.insert().values(Record{}));
    ASSERT_FALSE(r.has_value());
    EXPECT_EQ(r.error().code, ErrorCode::InvalidArgument);
}

TEST(DbRecord, UpdateValuesChangesOnlyTheMatchingRows) {
    auto conn = openMemory();
    ASSERT_NE(conn, nullptr);
    ASSERT_TRUE(conn->execute("CREATE TABLE u (id INTEGER, name TEXT, score REAL)").has_value());
    ASSERT_TRUE(conn->execute("INSERT INTO u VALUES (1, 'a', 1.0), (2, 'b', 2.0)").has_value());

    Record changes;
    changes.set("name", std::string{"renamed"}).set("score", std::optional<double>{});
    auto n = DB::execute(*conn, DB::Table{"u"}.update().values(changes)
                                    .where(DB::Table{"u"}.column("id") == 2));
    ASSERT_TRUE(n.has_value()) << n.error().message;
    EXPECT_EQ(*n, 1);

    auto rs = conn->query("SELECT name, score FROM u ORDER BY id");
    ASSERT_TRUE(rs.has_value());
    ASSERT_EQ(rs->rows.size(), 2u);
    EXPECT_EQ(std::get<std::string>(rs->rows[0][0]), "a");          // row 1 untouched
    EXPECT_EQ(std::get<std::string>(rs->rows[1][0]), "renamed");    // row 2 updated
    EXPECT_TRUE(std::holds_alternative<std::monostate>(rs->rows[1][1]));  // empty optional is NULL
}

TEST(DbRecord, UpdateValuesWithoutWhereIsStillRejected) {
    Record changes;
    changes.set("name", std::string{"x"});
    auto stmt = DB::Table{"u"}.update().values(changes).build();
    ASSERT_FALSE(stmt.has_value());
    EXPECT_EQ(stmt.error().code, ErrorCode::InvalidArgument);
}
