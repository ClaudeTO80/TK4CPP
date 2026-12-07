/**
 * @file Query.cpp
 * @brief Implementation of the database-independent query builders.
 * @details Every builder validates its state in build() and renders SQL through a Renderer, which is the
 *          only place where values become named parameters (`:p1`, `:p2`, ...).
 */
#include "TK4CPP/DB/Query.h"

#include <cstddef>
#include <string>
#include <expected>
#include <utility>
#include <vector>

#include "ExprAccess.h"

namespace TK4CPP::DB {

namespace {

/**
 * @brief Builds an InvalidArgument error.
 * @param message Description of the mistake.
 * @return The Error.
 */
Error invalid(std::string message) {
    return Error{ErrorCode::InvalidArgument, std::move(message)};
}

/**
 * @brief Turns SQL fragments and values into SQL text with named placeholders.
 * @details One Renderer belongs to one statement: placeholder numbers are unique within it.
 */
class Renderer {
public:
    /**
     * @brief Binds a value to a new placeholder.
     * @param value The value to bind.
     * @return The placeholder text, for example `:p3`.
     */
    std::string bind(Value value) {
        std::string name = "p" + std::to_string(++counter_);
        params_.emplace(name, std::move(value));
        return ":" + name;
    }

    /**
     * @brief Renders a condition, binding its values.
     * @param expr The condition.
     * @return The SQL text, or an InvalidArgument error if the condition is invalid.
     */
    Result<std::string> expr(const Expr& expr) {
        if (const auto& err = detail::ExprAccess::error(expr)) {
            return std::unexpected(invalid(*err));
        }
        const auto& pieces = detail::ExprAccess::pieces(expr);
        if (pieces.empty()) {
            return std::unexpected(invalid("empty condition"));
        }
        std::string sql;
        for (const auto& piece : pieces) {
            if (const auto* text = std::get_if<std::string>(&piece)) {
                sql += *text;
            } else {
                sql += bind(std::get<Value>(piece));
            }
        }
        return sql;
    }

    /** @brief Moves out the collected parameters. */
    Params takeParams() { return std::move(params_); }

private:
    Params params_;
    std::size_t counter_ = 0;
};

/**
 * @brief Renders a list of conditions joined with AND.
 * @details A single condition is not wrapped; several are each parenthesised.
 * @param renderer   The renderer that binds the values.
 * @param conditions The conditions, possibly empty.
 * @return The SQL text (empty when there are no conditions), or the first error.
 */
Result<std::string> renderConditions(Renderer& renderer, const std::vector<Expr>& conditions) {
    std::string sql;
    for (std::size_t i = 0; i < conditions.size(); ++i) {
        auto part = renderer.expr(conditions[i]);
        if (!part) {
            return std::unexpected(part.error());
        }
        if (i > 0) {
            sql += " AND ";
        }
        sql += conditions.size() > 1 ? "(" + *part + ")" : *part;
    }
    return sql;
}

/**
 * @brief Checks a table name and returns it quoted.
 * @param name The table name.
 * @return The quoted name, or an InvalidArgument error if it is empty.
 */
Result<std::string> tableRef(const std::string& name) {
    if (name.empty()) {
        return std::unexpected(invalid("table name is empty"));
    }
    return detail::quoteIdentifier(name);
}

/**
 * @brief Checks that a column reference is usable in a statement.
 * @param column The column.
 * @return Nothing on success, or an InvalidArgument error if the name is empty.
 */
Result<void> checkColumn(const Column& column) {
    if (column.name().empty()) {
        return std::unexpected(invalid("column name is empty"));
    }
    return {};
}

/**
 * @brief Checks that a column name given as plain text is usable.
 * @param name The column name.
 * @return Nothing on success, or an InvalidArgument error if the name is empty.
 */
Result<void> checkColumnName(const std::string& name) {
    if (name.empty()) {
        return std::unexpected(invalid("column name is empty"));
    }
    return {};
}

} // namespace

// ---------------------------------------------------------------------------
// Select
// ---------------------------------------------------------------------------

Select::Select(const Table& from) : table_(from.name()) {}

Select& Select::columns(std::initializer_list<Column> cols) {
    columns_.assign(cols.begin(), cols.end());
    return *this;
}

Select& Select::innerJoin(const Table& other, Expr on) {
    joins_.push_back(detail::JoinSpec{detail::JoinKind::Inner, other.name(), std::move(on)});
    return *this;
}

Select& Select::leftJoin(const Table& other, Expr on) {
    joins_.push_back(detail::JoinSpec{detail::JoinKind::Left, other.name(), std::move(on)});
    return *this;
}

Select& Select::where(Expr condition) {
    where_.push_back(std::move(condition));
    return *this;
}

Select& Select::orderBy(const Column& column, Order order) {
    order_.emplace_back(column, order);
    return *this;
}

Select& Select::limit(std::int64_t count) {
    limit_ = count;
    return *this;
}

Select& Select::offset(std::int64_t count) {
    offset_ = count;
    return *this;
}

Result<Statement> Select::build() const {
    auto from = tableRef(table_);
    if (!from) {
        return std::unexpected(from.error());
    }
    if (limit_ && *limit_ < 0) {
        return std::unexpected(invalid("LIMIT must not be negative"));
    }
    if (offset_ && *offset_ < 0) {
        return std::unexpected(invalid("OFFSET must not be negative"));
    }
    if (offset_ && !limit_) {
        return std::unexpected(invalid("OFFSET requires LIMIT"));
    }

    Renderer renderer;
    std::string sql = "SELECT ";
    if (columns_.empty()) {
        sql += "*";
    }
    for (std::size_t i = 0; i < columns_.size(); ++i) {
        if (auto ok = checkColumn(columns_[i]); !ok) {
            return std::unexpected(ok.error());
        }
        if (i > 0) {
            sql += ", ";
        }
        sql += detail::columnRef(columns_[i]);
    }
    sql += " FROM " + *from;

    for (const auto& join : joins_) {
        auto on = renderer.expr(join.on);
        if (!on) {
            return std::unexpected(on.error());
        }
        const std::string keyword = join.kind == detail::JoinKind::Inner ? " INNER JOIN " : " LEFT JOIN ";
        sql += keyword + detail::quoteIdentifier(join.table) + " ON " + *on;
    }

    auto conditions = renderConditions(renderer, where_);
    if (!conditions) {
        return std::unexpected(conditions.error());
    }
    if (!conditions->empty()) {
        sql += " WHERE " + *conditions;
    }

    for (std::size_t i = 0; i < order_.size(); ++i) {
        if (auto ok = checkColumn(order_[i].first); !ok) {
            return std::unexpected(ok.error());
        }
        sql += i == 0 ? " ORDER BY " : ", ";
        sql += detail::columnRef(order_[i].first);
        sql += order_[i].second == Order::Ascending ? " ASC" : " DESC";
    }

    if (limit_) {
        sql += " LIMIT " + std::to_string(*limit_);
    }
    if (offset_) {
        sql += " OFFSET " + std::to_string(*offset_);
    }
    return Statement{std::move(sql), renderer.takeParams()};
}

// ---------------------------------------------------------------------------
// Insert
// ---------------------------------------------------------------------------

Insert::Insert(const Table& into) : table_(into.name()) {}

Result<Statement> Insert::build() const {
    auto into = tableRef(table_);
    if (!into) {
        return std::unexpected(into.error());
    }
    if (values_.empty()) {
        return std::unexpected(invalid("INSERT without values: call set() at least once"));
    }

    Renderer renderer;
    std::string columns;
    std::string placeholders;
    for (std::size_t i = 0; i < values_.size(); ++i) {
        if (auto ok = checkColumnName(values_[i].first); !ok) {
            return std::unexpected(ok.error());
        }
        if (i > 0) {
            columns += ", ";
            placeholders += ", ";
        }
        columns += detail::quoteIdentifier(values_[i].first);
        placeholders += renderer.bind(values_[i].second);
    }
    std::string sql = "INSERT INTO " + *into + " (" + columns + ") VALUES (" + placeholders + ")";
    return Statement{std::move(sql), renderer.takeParams()};
}

// ---------------------------------------------------------------------------
// Update
// ---------------------------------------------------------------------------

Update::Update(const Table& table) : table_(table.name()) {}

Update& Update::where(Expr condition) {
    where_.push_back(std::move(condition));
    return *this;
}

Update& Update::all() {
    all_ = true;
    return *this;
}

Result<Statement> Update::build() const {
    auto target = tableRef(table_);
    if (!target) {
        return std::unexpected(target.error());
    }
    if (assignments_.empty()) {
        return std::unexpected(invalid("UPDATE without SET: call set() at least once"));
    }
    if (all_ && !where_.empty()) {
        return std::unexpected(invalid("all() cannot be combined with where()"));
    }
    if (!all_ && where_.empty()) {
        return std::unexpected(invalid("UPDATE without WHERE: add where() or call all() explicitly"));
    }

    Renderer renderer;
    std::string sql = "UPDATE " + *target + " SET ";
    for (std::size_t i = 0; i < assignments_.size(); ++i) {
        if (auto ok = checkColumnName(assignments_[i].first); !ok) {
            return std::unexpected(ok.error());
        }
        if (i > 0) {
            sql += ", ";
        }
        sql += detail::quoteIdentifier(assignments_[i].first) + " = " + renderer.bind(assignments_[i].second);
    }

    auto conditions = renderConditions(renderer, where_);
    if (!conditions) {
        return std::unexpected(conditions.error());
    }
    if (!conditions->empty()) {
        sql += " WHERE " + *conditions;
    }
    return Statement{std::move(sql), renderer.takeParams()};
}

// ---------------------------------------------------------------------------
// Delete
// ---------------------------------------------------------------------------

Delete::Delete(const Table& from) : table_(from.name()) {}

Delete& Delete::where(Expr condition) {
    where_.push_back(std::move(condition));
    return *this;
}

Delete& Delete::all() {
    all_ = true;
    return *this;
}

Result<Statement> Delete::build() const {
    auto source = tableRef(table_);
    if (!source) {
        return std::unexpected(source.error());
    }
    if (all_ && !where_.empty()) {
        return std::unexpected(invalid("all() cannot be combined with where()"));
    }
    if (!all_ && where_.empty()) {
        return std::unexpected(invalid("DELETE without WHERE: add where() or call all() explicitly"));
    }

    Renderer renderer;
    std::string sql = "DELETE FROM " + *source;
    auto conditions = renderConditions(renderer, where_);
    if (!conditions) {
        return std::unexpected(conditions.error());
    }
    if (!conditions->empty()) {
        sql += " WHERE " + *conditions;
    }
    return Statement{std::move(sql), renderer.takeParams()};
}

// ---------------------------------------------------------------------------
// Table
// ---------------------------------------------------------------------------

Table::Table(std::string name) : name_(std::move(name)) {}

Column Table::column(std::string column) const {
    return Column(name_, std::move(column));
}

Select Table::select() const {
    return Select(*this);
}

Insert Table::insert() const {
    return Insert(*this);
}

Update Table::update() const {
    return Update(*this);
}

Delete Table::remove() const {
    return Delete(*this);
}

// ---------------------------------------------------------------------------
// Execution
// ---------------------------------------------------------------------------

Result<std::int64_t> execute(IConnection& conn, const Statement& stmt) {
    return conn.execute(stmt.sql, stmt.params);
}

Result<ResultSet> query(IConnection& conn, const Statement& stmt) {
    return conn.query(stmt.sql, stmt.params);
}

} // namespace TK4CPP::DB
