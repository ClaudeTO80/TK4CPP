/**
 * @file DbQueryTest.cpp
 * @brief GoogleTest cases for the database-independent query builders (exact SQL, parameters, errors)
 *        and an end-to-end run on an in-memory SQLite database.
 */
#include <cstdint>
#include <initializer_list>
#include <string>
#include <type_traits>
#include <variant>

#include <gtest/gtest.h>

#include "TK4CPP/DB/DB.h"
#include "TK4CPP/DB/Query.h"

using namespace TK4CPP::DB;

namespace {

/**
 * @brief Expects a builder to succeed and returns its statement.
 * @param result The result of build().
 * @return The statement, or an empty one if the build failed.
 */
Statement mustBuild(const Result<Statement>& result) {
    EXPECT_TRUE(result.has_value()) << (result.has_value() ? "" : result.error().message);
    return result.has_value() ? *result : Statement{};
}

/** @brief Expects a builder to fail with InvalidArgument. */
void expectRejected(const Result<Statement>& result) {
    ASSERT_FALSE(result.has_value()) << "statement was accepted: " << result->sql;
    EXPECT_EQ(result.error().code, ErrorCode::InvalidArgument);
}

} // namespace

// ---------------------------------------------------------------------------
// SELECT
// ---------------------------------------------------------------------------

TEST(DbQuerySelect, AllColumnsWhenNoneSelected) {
    Table users{"users"};
    auto s = mustBuild(users.select().build());
    EXPECT_EQ(s.sql, R"(SELECT * FROM "users")");
    EXPECT_TRUE(s.params.empty());
}

TEST(DbQuerySelect, ColumnsAndWhereBindValues) {
    Table users{"users"};
    auto s = mustBuild(users.select()
                           .columns({users.column("id"), users.column("name")})
                           .where(users.column("age") >= 18)
                           .build());
    EXPECT_EQ(s.sql, R"(SELECT "users"."id", "users"."name" FROM "users" WHERE "users"."age" >= :p1)");
    ASSERT_EQ(s.params.size(), 1U);
    EXPECT_EQ(s.params.at("p1"), Value{std::int64_t{18}});
}

TEST(DbQuerySelect, SeveralWhereCallsAreAndCombined) {
    Table users{"users"};
    auto s = mustBuild(users.select()
                           .where(users.column("age") >= 18)
                           .where(users.column("name") == "Ann")
                           .build());
    EXPECT_EQ(s.sql, R"(SELECT * FROM "users" WHERE ("users"."age" >= :p1) AND ("users"."name" = :p2))");
    EXPECT_EQ(s.params.at("p2"), Value{std::string("Ann")});
}

TEST(DbQuerySelect, OperatorPrecedenceMatchesCpp) {
    Table users{"users"};
    Column a = users.column("age");
    Column n = users.column("name");
    Column i = users.column("id");
    auto s = mustBuild(users.select().where(((a >= 18) && (n == "Bob")) || !(i == 3)).build());
    EXPECT_EQ(s.sql, R"(SELECT * FROM "users" WHERE (("users"."age" >= :p1 AND "users"."name" = :p2) )"
                     R"(OR NOT ("users"."id" = :p3)))");
    EXPECT_EQ(s.params.at("p1"), Value{std::int64_t{18}});
    EXPECT_EQ(s.params.at("p2"), Value{std::string("Bob")});
    EXPECT_EQ(s.params.at("p3"), Value{std::int64_t{3}});
}

TEST(DbQuerySelect, NullComparisonsBecomeIsNull) {
    Table users{"users"};
    auto isNull = mustBuild(users.select().where(users.column("name") == Value{}).build());
    EXPECT_EQ(isNull.sql, R"(SELECT * FROM "users" WHERE "users"."name" IS NULL)");
    EXPECT_TRUE(isNull.params.empty());

    auto notNull = mustBuild(users.select().where(users.column("name") != Value{}).build());
    EXPECT_EQ(notNull.sql, R"(SELECT * FROM "users" WHERE "users"."name" IS NOT NULL)");
}

TEST(DbQuerySelect, OrderingAgainstNullIsRejected) {
    Table users{"users"};
    expectRejected(users.select().where(users.column("age") < Value{}).build());
}

TEST(DbQuerySelect, InListBindsEveryValue) {
    Table users{"users"};
    auto s = mustBuild(users.select().where(users.column("id").in({1, 2, 3})).build());
    EXPECT_EQ(s.sql, R"(SELECT * FROM "users" WHERE "users"."id" IN (:p1, :p2, :p3))");
    EXPECT_EQ(s.params.size(), 3U);
}

TEST(DbQuerySelect, EmptyInListIsRejected) {
    Table users{"users"};
    expectRejected(users.select().where(users.column("id").in(std::initializer_list<int>{})).build());
}

TEST(DbQuerySelect, BetweenAndLikeRender) {
    Table users{"users"};
    auto s = mustBuild(users.select()
                           .where(users.column("age").between(18, 65) && users.column("name").like("A%"))
                           .build());
    EXPECT_EQ(s.sql, R"(SELECT * FROM "users" WHERE ("users"."age" BETWEEN :p1 AND :p2 AND "users"."name" LIKE :p3))");
    EXPECT_EQ(s.params.at("p3"), Value{std::string("A%")});
}

TEST(DbQuerySelect, RawConditionIsCopiedAsIs) {
    Table users{"users"};
    auto s = mustBuild(users.select().where(Expr::raw("1 = 1")).build());
    EXPECT_EQ(s.sql, R"(SELECT * FROM "users" WHERE 1 = 1)");
}

TEST(DbQuerySelect, IdentifiersAreQuotedAndEscaped) {
    Table odd{"my\"table"};
    auto s = mustBuild(odd.select().build());
    EXPECT_EQ(s.sql, R"(SELECT * FROM "my""table")");
}

TEST(DbQuerySelect, InnerAndLeftJoins) {
    Table users{"users"};
    Table orders{"orders"};
    Table items{"items"};
    auto s = mustBuild(users.select()
                           .columns({users.column("name"), orders.column("total")})
                           .innerJoin(orders, users.column("id") == orders.column("user_id"))
                           .leftJoin(items, orders.column("id") == items.column("order_id"))
                           .build());
    EXPECT_EQ(s.sql,
              R"(SELECT "users"."name", "orders"."total" FROM "users" )"
              R"(INNER JOIN "orders" ON "users"."id" = "orders"."user_id" )"
              R"(LEFT JOIN "items" ON "orders"."id" = "items"."order_id")");
}

TEST(DbQuerySelect, OrderLimitOffset) {
    Table users{"users"};
    auto s = mustBuild(users.select()
                           .orderBy(users.column("age"), Order::Descending)
                           .orderBy(users.column("name"))
                           .limit(10)
                           .offset(20)
                           .build());
    EXPECT_EQ(s.sql,
              R"(SELECT * FROM "users" ORDER BY "users"."age" DESC, "users"."name" ASC LIMIT 10 OFFSET 20)");
}

TEST(DbQuerySelect, OffsetWithoutLimitIsRejected) {
    Table users{"users"};
    expectRejected(users.select().offset(5).build());
}

TEST(DbQuerySelect, NegativeLimitIsRejected) {
    Table users{"users"};
    expectRejected(users.select().limit(-1).build());
}

TEST(DbQuerySelect, EmptyTableNameIsRejected) {
    Table nameless{""};
    expectRejected(nameless.select().build());
}

TEST(DbQuerySelect, EmptyColumnNameIsRejected) {
    Table users{"users"};
    expectRejected(users.select().where(users.column("") == 1).build());
}

// ---------------------------------------------------------------------------
// INSERT
// ---------------------------------------------------------------------------

TEST(DbQueryInsert, RendersColumnsAndBoundValues) {
    Table users{"users"};
    auto s = mustBuild(users.insert().set("name", "Ann").set("age", 30).build());
    EXPECT_EQ(s.sql, R"(INSERT INTO "users" ("name", "age") VALUES (:p1, :p2))");
    EXPECT_EQ(s.params.at("p1"), Value{std::string("Ann")});
    EXPECT_EQ(s.params.at("p2"), Value{std::int64_t{30}});
}

TEST(DbQueryInsert, NullValueIsBound) {
    Table users{"users"};
    auto s = mustBuild(users.insert().set("note", Value{}).build());
    EXPECT_EQ(s.params.at("p1"), Value{});
}

TEST(DbQueryInsert, WithoutValuesIsRejected) {
    Table users{"users"};
    expectRejected(users.insert().build());
}

// ---------------------------------------------------------------------------
// UPDATE
// ---------------------------------------------------------------------------

TEST(DbQueryUpdate, RendersSetAndWhere) {
    Table users{"users"};
    auto s = mustBuild(users.update().set("age", 31).where(users.column("id") == 7).build());
    EXPECT_EQ(s.sql, R"(UPDATE "users" SET "age" = :p1 WHERE "users"."id" = :p2)");
    EXPECT_EQ(s.params.at("p1"), Value{std::int64_t{31}});
    EXPECT_EQ(s.params.at("p2"), Value{std::int64_t{7}});
}

TEST(DbQueryUpdate, WithoutWhereIsRejected) {
    Table users{"users"};
    expectRejected(users.update().set("age", 31).build());
}

TEST(DbQueryUpdate, AllAllowsUpdatingEveryRow) {
    Table users{"users"};
    auto s = mustBuild(users.update().set("age", 31).all().build());
    EXPECT_EQ(s.sql, R"(UPDATE "users" SET "age" = :p1)");
}

TEST(DbQueryUpdate, AllWithWhereIsRejected) {
    Table users{"users"};
    expectRejected(users.update().set("age", 31).all().where(users.column("id") == 1).build());
}

TEST(DbQueryUpdate, WithoutSetIsRejected) {
    Table users{"users"};
    expectRejected(users.update().where(users.column("id") == 1).build());
}

// ---------------------------------------------------------------------------
// DELETE
// ---------------------------------------------------------------------------

TEST(DbQueryDelete, RendersWhere) {
    Table users{"users"};
    auto s = mustBuild(users.remove().where(users.column("id") == 1).build());
    EXPECT_EQ(s.sql, R"(DELETE FROM "users" WHERE "users"."id" = :p1)");
}

TEST(DbQueryDelete, WithoutWhereIsRejected) {
    Table users{"users"};
    expectRejected(users.remove().build());
}

TEST(DbQueryDelete, AllDeletesEveryRow) {
    Table users{"users"};
    auto s = mustBuild(users.remove().all().build());
    EXPECT_EQ(s.sql, R"(DELETE FROM "users")");
}

// ---------------------------------------------------------------------------
// Safety
// ---------------------------------------------------------------------------

TEST(DbQuerySafety, ValuesAreNeverInlinedIntoSql) {
    Table users{"users"};
    const std::string hostile = "x'); DROP TABLE users; --";
    auto ins = mustBuild(users.insert().set("name", hostile).build());
    EXPECT_EQ(ins.sql.find("DROP"), std::string::npos);
    EXPECT_EQ(ins.params.at("p1"), Value{hostile});

    auto sel = mustBuild(users.select().where(users.column("name") == hostile).build());
    EXPECT_EQ(sel.sql.find("DROP"), std::string::npos);
    EXPECT_EQ(sel.params.at("p1"), Value{hostile});
}

// ---------------------------------------------------------------------------
// End-to-end on in-memory SQLite
// ---------------------------------------------------------------------------

TEST(DbQueryEndToEnd, InsertSelectUpdateDelete) {
    auto conn = connect({"sqlite3", "db=:memory:"});
    ASSERT_TRUE(conn.has_value()) << conn.error().message;
    IConnection& db = **conn;
    ASSERT_TRUE(db.execute("CREATE TABLE people (id INTEGER, name TEXT, age INTEGER)").has_value());

    Table people{"people"};
    ASSERT_TRUE(execute(db, people.insert().set("id", 1).set("name", "Ann").set("age", 30)).has_value());
    ASSERT_TRUE(execute(db, people.insert().set("id", 2).set("name", "Bob").set("age", 17)).has_value());
    ASSERT_TRUE(execute(db, people.insert().set("id", 3).set("name", "Carl").set("age", Value{})).has_value());

    auto adults = query(db, people.select()
                                .columns({people.column("name")})
                                .where(people.column("age") >= 18)
                                .orderBy(people.column("name")));
    ASSERT_TRUE(adults.has_value()) << adults.error().message;
    ASSERT_EQ(adults->rows.size(), 1U);
    EXPECT_EQ(std::get<std::string>(adults->rows[0][0]), "Ann");

    auto updated = execute(db, people.update().set("age", 31).where(people.column("name") == "Ann"));
    ASSERT_TRUE(updated.has_value()) << updated.error().message;
    EXPECT_EQ(*updated, 1);

    auto deleted = execute(db, people.remove().where(people.column("age") < 18));
    ASSERT_TRUE(deleted.has_value()) << deleted.error().message;
    EXPECT_EQ(*deleted, 1);

    auto unknownAge = query(db, people.select().where(people.column("age").isNull()));
    ASSERT_TRUE(unknownAge.has_value()) << unknownAge.error().message;
    ASSERT_EQ(unknownAge->rows.size(), 1U);
    EXPECT_EQ(std::get<std::string>(unknownAge->rows[0][1]), "Carl");

    auto everyone = query(db, people.select());
    ASSERT_TRUE(everyone.has_value());
    EXPECT_EQ(everyone->rows.size(), 2U);
}

TEST(DbQueryEndToEnd, UnsafeDeleteIsRejectedAndTableUntouched) {
    auto conn = connect({"sqlite3", "db=:memory:"});
    ASSERT_TRUE(conn.has_value()) << conn.error().message;
    IConnection& db = **conn;
    ASSERT_TRUE(db.execute("CREATE TABLE t (id INTEGER)").has_value());
    Table t{"t"};
    ASSERT_TRUE(execute(db, t.insert().set("id", 1)).has_value());

    auto rejected = execute(db, t.remove());
    ASSERT_FALSE(rejected.has_value());
    EXPECT_EQ(rejected.error().code, ErrorCode::InvalidArgument);

    auto rows = query(db, t.select());
    ASSERT_TRUE(rows.has_value());
    EXPECT_EQ(rows->rows.size(), 1U);
}

// ---------------------------------------------------------------------------
// Aliases, aggregates, GROUP BY / HAVING, subqueries
// ---------------------------------------------------------------------------

namespace {

/** @brief Renders a Value as text, to compare results regardless of the declared type. */
std::string asText(const Value& v) {
    return std::visit(
        [](const auto& x) -> std::string {
            using T = std::decay_t<decltype(x)>;
            if constexpr (std::is_same_v<T, std::string>) {
                return x;
            } else if constexpr (std::is_same_v<T, std::monostate>) {
                return "NULL";
            } else if constexpr (std::is_same_v<T, Blob>) {
                return "BLOB";
            } else {
                return std::to_string(x);
            }
        },
        v);
}

} // namespace

TEST(DbQueryAlias, TableAndColumnAliases) {
    Table users{"users"};
    auto u = users.as("u");
    auto s = mustBuild(Select(u).columns({u.column("name").as("n")}).where(u.column("id") == 1).build());
    EXPECT_EQ(s.sql, R"(SELECT "u"."name" AS "n" FROM "users" AS "u" WHERE "u"."id" = :p1)");
}

TEST(DbQueryAlias, JoinWithAliases) {
    Table users{"users"};
    Table orders{"orders"};
    auto u = users.as("u");
    auto o = orders.as("o");
    auto s = mustBuild(Select(u)
                           .columns({u.column("name"), o.column("total")})
                           .innerJoin(o, u.column("id") == o.column("user_id"))
                           .build());
    EXPECT_EQ(s.sql,
              R"(SELECT "u"."name", "o"."total" FROM "users" AS "u" )"
              R"(INNER JOIN "orders" AS "o" ON "u"."id" = "o"."user_id")");
}

TEST(DbQueryAggregate, GroupByHavingWithSum) {
    auto o = Table{"orders"}.as("o");
    auto spent = Column::sum(o.column("total")).as("spent");
    auto s = mustBuild(Select(o)
                           .columns({o.column("user_id"), spent})
                           .groupBy({o.column("user_id")})
                           .having(Column::sum(o.column("total")) > 100)
                           .orderBy(o.column("user_id"))
                           .build());
    EXPECT_EQ(s.sql,
              R"(SELECT "o"."user_id", SUM("o"."total") AS "spent" FROM "orders" AS "o" )"
              R"(GROUP BY "o"."user_id" HAVING SUM("o"."total") > :p1 ORDER BY "o"."user_id" ASC)");
    EXPECT_EQ(s.params.at("p1"), Value{std::int64_t{100}});
}

TEST(DbQueryAggregate, CountStarAndCountDistinct) {
    auto o = Table{"orders"}.as("o");
    auto s = mustBuild(Select(o)
                           .columns({o.column("user_id"), Column::count().as("n")})
                           .groupBy({o.column("user_id")})
                           .having(Column::count() > 1)
                           .build());
    EXPECT_EQ(s.sql,
              R"(SELECT "o"."user_id", COUNT(*) AS "n" FROM "orders" AS "o" )"
              R"(GROUP BY "o"."user_id" HAVING COUNT(*) > :p1)");

    auto d = mustBuild(Select(o).columns({Column::countDistinct(o.column("user_id"))}).build());
    EXPECT_EQ(d.sql, R"(SELECT COUNT(DISTINCT "o"."user_id") FROM "orders" AS "o")");
}

TEST(DbQueryAggregate, OrderByAliasUsesUnqualifiedName) {
    Table orders{"orders"};
    auto s = mustBuild(Select(orders)
                           .columns({Column::sum(orders.column("total")).as("spent")})
                           .orderBy(Column("", "spent"), Order::Descending)
                           .build());
    EXPECT_EQ(s.sql, R"(SELECT SUM("orders"."total") AS "spent" FROM "orders" ORDER BY "spent" DESC)");
}

TEST(DbQuerySubquery, InSubqueryInWhere) {
    Table users{"users"};
    auto o = Table{"orders"}.as("o");
    auto big = Select(o).columns({o.column("user_id")}).where(o.column("total") > 100);
    auto s = mustBuild(users.select().where(users.column("id").in(big)).build());
    EXPECT_EQ(s.sql,
              R"(SELECT * FROM "users" WHERE "users"."id" IN )"
              R"((SELECT "o"."user_id" FROM "orders" AS "o" WHERE "o"."total" > :p1))");
    EXPECT_EQ(s.params.at("p1"), Value{std::int64_t{100}});
}

TEST(DbQuerySubquery, NotInSubquery) {
    Table users{"users"};
    auto o = Table{"orders"}.as("o");
    auto big = Select(o).columns({o.column("user_id")}).where(o.column("total") > 100);
    auto s = mustBuild(users.select().where(users.column("id").notIn(big)).build());
    EXPECT_EQ(s.sql,
              R"(SELECT * FROM "users" WHERE NOT ("users"."id" IN )"
              R"((SELECT "o"."user_id" FROM "orders" AS "o" WHERE "o"."total" > :p1)))");
}

TEST(DbQuerySubquery, CorrelatedExists) {
    Table users{"users"};
    auto o = Table{"orders"}.as("o");
    auto match = Select(o).where(o.column("user_id") == users.column("id"));
    auto s = mustBuild(users.select().where(Expr::exists(match)).build());
    EXPECT_EQ(s.sql,
              R"(SELECT * FROM "users" WHERE EXISTS )"
              R"((SELECT * FROM "orders" AS "o" WHERE "o"."user_id" = "users"."id"))");
}

TEST(DbQuerySubquery, ScalarSubqueryComparison) {
    Table users{"users"};
    auto x = Table{"users"}.as("x");
    auto avgAge = Select(x).columns({Column::avg(x.column("age"))});
    auto s = mustBuild(users.select().where(users.column("age") > avgAge).build());
    EXPECT_EQ(s.sql,
              R"(SELECT * FROM "users" WHERE "users"."age" > )"
              R"((SELECT AVG("x"."age") FROM "users" AS "x"))");
}

TEST(DbQuerySubquery, DerivedTableInFrom) {
    auto o = Table{"orders"}.as("o");
    auto perUser = Select(o).columns({o.column("user_id").as("uid")});
    auto s = mustBuild(Select::fromSubquery(perUser, "t").columns({Column("t", "uid")}).build());
    EXPECT_EQ(s.sql, R"(SELECT "t"."uid" FROM (SELECT "o"."user_id" AS "uid" FROM "orders" AS "o") AS "t")");
}

TEST(DbQuerySubquery, SubqueryParametersAreNumberedInSqlOrder) {
    Table users{"users"};
    auto o = Table{"orders"}.as("o");
    auto big = Select(o).columns({o.column("user_id")}).where(o.column("total") > 100);
    auto s = mustBuild(users.select()
                           .where(users.column("age") >= 18)
                           .where(users.column("id").in(big))
                           .build());
    EXPECT_EQ(s.params.at("p1"), Value{std::int64_t{18}});
    EXPECT_EQ(s.params.at("p2"), Value{std::int64_t{100}});
}

TEST(DbQueryAlias, EmptyAliasesAndInvalidColumnsAreRejected) {
    Table users{"users"};
    expectRejected(Select(users.as("")).build());
    expectRejected(Select(users).columns({users.column("name").as("")}).build());
    expectRejected(Select::fromSubquery(Select(users), "").build());
    expectRejected(Select(users).columns({Column::sum(Column(""))}).build());
    expectRejected(Select(users).groupBy({users.column("")}).build());
    expectRejected(Select(users).having(Column::sum(Column("")) > 1).build());
}

TEST(DbQueryEndToEnd, AliasesJoinGroupByHavingAndSubquery) {
    auto conn = connect({"sqlite3", "db=:memory:"});
    ASSERT_TRUE(conn.has_value()) << conn.error().message;
    IConnection& db = **conn;
    ASSERT_TRUE(db.execute("CREATE TABLE users (id INTEGER, name TEXT)").has_value());
    ASSERT_TRUE(db.execute("CREATE TABLE orders (user_id INTEGER, total INTEGER)").has_value());

    Table users{"users"};
    Table orders{"orders"};
    ASSERT_TRUE(execute(db, users.insert().set("id", 1).set("name", "Ann")).has_value());
    ASSERT_TRUE(execute(db, users.insert().set("id", 2).set("name", "Bob")).has_value());
    ASSERT_TRUE(execute(db, users.insert().set("id", 3).set("name", "Carl")).has_value());
    ASSERT_TRUE(execute(db, orders.insert().set("user_id", 1).set("total", 50)).has_value());
    ASSERT_TRUE(execute(db, orders.insert().set("user_id", 1).set("total", 70)).has_value());
    ASSERT_TRUE(execute(db, orders.insert().set("user_id", 2).set("total", 10)).has_value());
    ASSERT_TRUE(execute(db, orders.insert().set("user_id", 3).set("total", 300)).has_value());

    auto u = users.as("u");
    auto o = orders.as("o");
    auto report = Select(u)
                      .columns({u.column("name"), Column::sum(o.column("total")).as("spent")})
                      .innerJoin(o, u.column("id") == o.column("user_id"))
                      .groupBy({u.column("name")})
                      .having(Column::sum(o.column("total")) > 100)
                      .orderBy(u.column("name"));
    auto rows = query(db, report);
    ASSERT_TRUE(rows.has_value()) << rows.error().message;
    ASSERT_EQ(rows->rows.size(), 2U);
    EXPECT_EQ(std::get<std::string>(rows->rows[0][0]), "Ann");
    EXPECT_EQ(asText(rows->rows[0][1]), "120");
    EXPECT_EQ(std::get<std::string>(rows->rows[1][0]), "Carl");
    EXPECT_EQ(asText(rows->rows[1][1]), "300");

    auto bigOrderers = Select(o).columns({o.column("user_id")}).where(o.column("total") > 60);
    auto withBigOrders = query(db, Select(u)
                                       .columns({u.column("name")})
                                       .where(u.column("id").in(bigOrderers))
                                       .orderBy(u.column("name")));
    ASSERT_TRUE(withBigOrders.has_value()) << withBigOrders.error().message;
    ASSERT_EQ(withBigOrders->rows.size(), 2U);
    EXPECT_EQ(std::get<std::string>(withBigOrders->rows[0][0]), "Ann");
    EXPECT_EQ(std::get<std::string>(withBigOrders->rows[1][0]), "Carl");
}
