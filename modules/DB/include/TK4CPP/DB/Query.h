/**
 * @file Query.h
 * @brief Database-independent builders for SELECT, INSERT, UPDATE and DELETE statements.
 * @details The builders describe an operation with plain C++ calls and produce a Statement: SQL text
 *          with named `:pN` placeholders plus the values that bind them. Nothing is sent to a database
 *          until execute() or query() is called with a connection, so the same description runs on any
 *          backend.
 *
 * @par Example
 * @code
 * using namespace TK4CPP::DB;
 * Table users = Table{"users"}.as("u");
 * Table orders = Table{"orders"}.as("o");
 *
 * auto report = Select(users)
 *                   .columns({users.column("name"), Column::sum(orders.column("total")).as("spent")})
 *                   .innerJoin(orders, users.column("id") == orders.column("user_id"))
 *                   .groupBy({users.column("name")})
 *                   .having(Column::sum(orders.column("total")) > 100)
 *                   .orderBy(users.column("name"));
 *
 * auto rows = query(*conn, report);                       // Result<ResultSet>
 * execute(*conn, Insert(users).set("name", "Ann"));       // see Table::insert()
 * @endcode
 *
 * @par Safety
 * - Every literal value is bound as a parameter; identifiers are quoted. User input never becomes SQL text.
 * - UPDATE and DELETE without a WHERE condition are rejected unless all() is called explicitly.
 * - Problems are reported when build() (or execute()/query()) runs, as Error with ErrorCode::InvalidArgument.
 */
#pragma once

#include <concepts>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "TK4CPP/DB/Connection.h"
#include "TK4CPP/DB/Error.h"
#include "TK4CPP/DB/Expr.h"
#include "TK4CPP/DB/Export.h"
#include "TK4CPP/DB/Record.h"
#include "TK4CPP/DB/Value.h"

namespace TK4CPP::DB {

/**
 * @struct Statement
 * @brief A complete SQL statement ready for a connection: text with `:name` placeholders plus values.
 */
struct TK4CPP_DB_EXPORT Statement {
    std::string sql;   ///< SQL text, with named placeholders such as `:p1`.
    Params params;     ///< Values for the placeholders, keyed without the colon.
};

/** @brief Sort direction of an ORDER BY term. */
enum class Order {
    Ascending,  ///< `ASC`, the default.
    Descending  ///< `DESC`.
};

class Select;
class Table;

namespace detail {

/** @brief Kind of a JOIN. */
enum class JoinKind { Inner, Left };

/**
 * @brief A row source of a SELECT: a table (with optional alias) or a derived table (a subquery with an alias).
 */
struct Source {
    std::string name;                         ///< Table name; empty for a derived table.
    std::optional<std::string> alias;         ///< Alias, mandatory for a derived table.
    std::shared_ptr<const Select> subquery;   ///< The subquery of a derived table; null for a table.
};

/** @brief One JOIN of a SELECT: kind, row source and ON condition. */
struct JoinSpec {
    JoinKind kind;
    Source source;
    Expr on;
};

/** @brief Internal access to the private state of Select (implemented in Query.cpp). */
struct SelectAccess;

} // namespace detail

/**
 * @class Select
 * @brief Builder for a SELECT statement: one row source, joins, filters, grouping, ordering and paging.
 * @details Without columns() the statement selects `*`. Several where() or having() calls are combined
 *          with AND. OFFSET requires LIMIT, because the two keywords are not portable without it.
 *          A Select can be a subquery: pass it to Column::in(), Expr::exists(), a comparison operator,
 *          or fromSubquery() to use it as a derived table.
 */
class TK4CPP_DB_EXPORT Select {
public:
    /**
     * @brief Starts a SELECT from a table (or a table alias).
     * @param from The table to read; use Table::as() for an alias.
     */
    explicit Select(const Table& from);

    /**
     * @brief Starts a SELECT from a derived table: a subquery used as a row source.
     * @param sub   The subquery.
     * @param alias The alias of the derived table; must not be empty.
     * @return The builder.
     */
    [[nodiscard]] static Select fromSubquery(const Select& sub, std::string alias);

    /**
     * @brief Sets the selected columns and expressions. Replaces any previous list.
     * @param cols Columns, possibly aggregates or aliased with as().
     * @return This builder.
     */
    Select& columns(std::initializer_list<Column> cols);

    /**
     * @brief Adds an INNER JOIN with a table (or a table alias).
     * @param other The table to join.
     * @param on    The join condition.
     * @return This builder.
     */
    Select& innerJoin(const Table& other, Expr on);

    /**
     * @brief Adds an INNER JOIN with a derived table.
     * @param sub   The subquery to join.
     * @param alias The alias of the derived table; must not be empty.
     * @param on    The join condition.
     * @return This builder.
     */
    Select& innerJoin(const Select& sub, std::string alias, Expr on);

    /**
     * @brief Adds a LEFT JOIN with a table (or a table alias).
     * @param other The table to join.
     * @param on    The join condition.
     * @return This builder.
     */
    Select& leftJoin(const Table& other, Expr on);

    /**
     * @brief Adds a LEFT JOIN with a derived table.
     * @param sub   The subquery to join.
     * @param alias The alias of the derived table; must not be empty.
     * @param on    The join condition.
     * @return This builder.
     */
    Select& leftJoin(const Select& sub, std::string alias, Expr on);

    /**
     * @brief Adds a WHERE condition, combined with AND with the previous ones.
     * @param condition The condition, built with Column operators.
     * @return This builder.
     */
    Select& where(Expr condition);

    /**
     * @brief Sets the GROUP BY columns. Replaces any previous list.
     * @param cols The grouping columns.
     * @return This builder.
     */
    Select& groupBy(std::initializer_list<Column> cols);

    /**
     * @brief Adds a HAVING condition, combined with AND with the previous ones.
     * @param condition The condition on groups, usually with aggregates: `Column::sum(...) > 100`.
     * @return This builder.
     */
    Select& having(Expr condition);

    /**
     * @brief Adds an ORDER BY term.
     * @param column The column to sort by; use `Column("", alias)` to sort by a SELECT-list alias.
     * @param order  Sort direction.
     * @return This builder.
     */
    Select& orderBy(const Column& column, Order order = Order::Ascending);

    /**
     * @brief Limits the number of returned rows.
     * @param count Maximum number of rows; must not be negative.
     * @return This builder.
     */
    Select& limit(std::int64_t count);

    /**
     * @brief Skips rows before returning. Requires limit().
     * @param count Number of rows to skip; must not be negative.
     * @return This builder.
     */
    Select& offset(std::int64_t count);

    /**
     * @brief Produces the statement.
     * @return The Statement, or an Error (InvalidArgument) describing the problem.
     */
    [[nodiscard]] Result<Statement> build() const;

private:
    friend struct detail::SelectAccess;

    /** @brief Starts a SELECT from an already described row source. */
    explicit Select(detail::Source from);

    detail::Source from_;
    std::vector<Column> columns_;
    std::vector<detail::JoinSpec> joins_;
    std::vector<Expr> where_;
    std::vector<Column> groupBy_;
    std::vector<Expr> having_;
    std::vector<std::pair<Column, Order>> order_;
    std::optional<std::int64_t> limit_;
    std::optional<std::int64_t> offset_;
};

/**
 * @class Insert
 * @brief Builder for an INSERT statement with one row of values.
 */
class TK4CPP_DB_EXPORT Insert {
public:
    /**
     * @brief Starts an INSERT into a table.
     * @param into The destination table.
     */
    explicit Insert(const Table& into);

    /**
     * @brief Sets the value of one column. Calling it again for the same column is an error at build time.
     * @tparam T A ValueLike type: Value, an integer, a floating-point number or a string.
     * @param column The column name.
     * @param value  The value to store; a Value holding NULL stores NULL.
     * @return This builder.
     */
    template <ValueLike T>
    Insert& set(std::string column, T value) {
        values_.emplace_back(std::move(column), detail::toValue(std::move(value)));
        return *this;
    }

    /**
     * @brief Sets one value per column of a Record, in the record's column order.
     * @param record The row to insert; a column already set on this builder is an error at build time.
     * @return This builder.
     */
    Insert& values(const Record& record);

    /**
     * @brief Produces the statement.
     * @return The Statement, or an Error (InvalidArgument) when no value was set.
     */
    [[nodiscard]] Result<Statement> build() const;

private:
    std::string table_;
    std::vector<std::pair<std::string, Value>> values_;
};

/**
 * @class Update
 * @brief Builder for an UPDATE statement.
 * @details A WHERE condition is required unless all() is called, to avoid updating every row by mistake.
 */
class TK4CPP_DB_EXPORT Update {
public:
    /**
     * @brief Starts an UPDATE of a table.
     * @param table The table to update.
     */
    explicit Update(const Table& table);

    /**
     * @brief Sets the new value of one column.
     * @tparam T A ValueLike type.
     * @param column The column name.
     * @param value  The new value.
     * @return This builder.
     */
    template <ValueLike T>
    Update& set(std::string column, T value) {
        assignments_.emplace_back(std::move(column), detail::toValue(std::move(value)));
        return *this;
    }

    /**
     * @brief Sets one assignment per column of a Record, in the record's column order.
     * @param record The new values; a column already set on this builder is an error at build time.
     * @return This builder.
     */
    Update& values(const Record& record);

    /**
     * @brief Adds a WHERE condition, combined with AND with the previous ones.
     * @param condition The rows to update.
     * @return This builder.
     */
    Update& where(Expr condition);

    /**
     * @brief Allows the statement to run without a WHERE condition: every row is updated.
     * @return This builder.
     */
    Update& all();

    /**
     * @brief Produces the statement.
     * @return The Statement, or an Error (InvalidArgument) when there is no SET, when there is no
     *         WHERE and all() was not called, or when both are given.
     */
    [[nodiscard]] Result<Statement> build() const;

private:
    std::string table_;
    std::vector<std::pair<std::string, Value>> assignments_;
    std::vector<Expr> where_;
    bool all_ = false;
};

/**
 * @class Delete
 * @brief Builder for a DELETE statement.
 * @details A WHERE condition is required unless all() is called, to avoid deleting every row by mistake.
 */
class TK4CPP_DB_EXPORT Delete {
public:
    /**
     * @brief Starts a DELETE from a table.
     * @param from The table to delete from.
     */
    explicit Delete(const Table& from);

    /**
     * @brief Adds a WHERE condition, combined with AND with the previous ones.
     * @param condition The rows to delete.
     * @return This builder.
     */
    Delete& where(Expr condition);

    /**
     * @brief Allows the statement to run without a WHERE condition: every row is deleted.
     * @return This builder.
     */
    Delete& all();

    /**
     * @brief Produces the statement.
     * @return The Statement, or an Error (InvalidArgument) when there is no WHERE and all() was not
     *         called, or when both are given.
     */
    [[nodiscard]] Result<Statement> build() const;

private:
    std::string table_;
    std::vector<Expr> where_;
    bool all_ = false;
};

/**
 * @class Table
 * @brief A table name with an optional alias: the entry point for columns and statements.
 * @details Table is a lightweight value: copy it freely. Columns obtained from it are qualified with its
 *          alias when it has one, otherwise with its name, so they stay unambiguous in joins.
 */
class TK4CPP_DB_EXPORT Table {
public:
    /**
     * @brief Names a table.
     * @param name The table name, as it appears in the database.
     */
    explicit Table(std::string name);

    /** @brief The table name. */
    [[nodiscard]] const std::string& name() const noexcept { return name_; }

    /** @brief The alias, if one was set with as(). */
    [[nodiscard]] const std::optional<std::string>& alias() const noexcept { return alias_; }

    /**
     * @brief A copy of this table with an alias, rendered as `"table" AS "alias"` in FROM and JOIN.
     * @param alias The alias; must not be empty.
     * @return The aliased table.
     */
    [[nodiscard]] Table as(std::string alias) const;

    /**
     * @brief A column of this table, qualified with the alias when there is one.
     * @param column The column name.
     * @return The qualified column.
     */
    [[nodiscard]] Column column(std::string column) const;

    /** @brief Starts a SELECT from this table. */
    [[nodiscard]] Select select() const;

    /** @brief Starts an INSERT into this table. */
    [[nodiscard]] Insert insert() const;

    /** @brief Starts an UPDATE of this table. */
    [[nodiscard]] Update update() const;

    /** @brief Starts a DELETE from this table. */
    [[nodiscard]] Delete remove() const;

private:
    std::string name_;
    std::optional<std::string> alias_;
};

/**
 * @brief Runs a statement that does not return rows.
 * @param conn The open connection.
 * @param stmt The statement to run.
 * @return The number of affected rows, or an Error.
 */
TK4CPP_DB_EXPORT Result<std::int64_t> execute(IConnection& conn, const Statement& stmt);

/**
 * @brief Runs a query and returns all of its rows.
 * @param conn The open connection.
 * @param stmt The statement to run.
 * @return The ResultSet, or an Error.
 */
TK4CPP_DB_EXPORT Result<ResultSet> query(IConnection& conn, const Statement& stmt);

/**
 * @concept Buildable
 * @brief A builder that can produce a Statement with build().
 */
template <class Q>
concept Buildable = requires(const Q& q) {
    { q.build() } -> std::same_as<Result<Statement>>;
};

/**
 * @brief Builds a statement from a builder and runs it without rows.
 * @tparam Q A builder type (Select, Insert, Update or Delete).
 * @param conn The open connection.
 * @param q    The builder.
 * @return The number of affected rows, or the build or execution Error.
 */
template <Buildable Q>
Result<std::int64_t> execute(IConnection& conn, const Q& q) {
    auto stmt = q.build();
    if (!stmt) {
        return std::unexpected(stmt.error());
    }
    return execute(conn, *stmt);
}

/**
 * @brief Builds a statement from a builder and runs it, returning its rows.
 * @tparam Q A builder type (Select is the usual one).
 * @param conn The open connection.
 * @param q    The builder.
 * @return The ResultSet, or the build or execution Error.
 */
template <Buildable Q>
Result<ResultSet> query(IConnection& conn, const Q& q) {
    auto stmt = q.build();
    if (!stmt) {
        return std::unexpected(stmt.error());
    }
    return query(conn, *stmt);
}

} // namespace TK4CPP::DB
