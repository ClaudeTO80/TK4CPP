/**
 * @file Query.cpp
 * @brief Implementation of the database-independent query builders.
 * @details Every builder validates its state in build() and renders SQL through a Renderer, which is the
 *          only place where values become named parameters (`:p1`, `:p2`, ...). A subquery is rendered by
 *          the same Renderer, so the parameters of the whole statement are numbered in SQL order.
 */
#include "TK4CPP/DB/Query.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <string>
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

} // namespace

namespace detail {

class Renderer;

/**
 * @brief Friend of Select: renders the SELECT statement and its row sources.
 */
struct SelectAccess {
    /**
     * @brief Renders a SELECT statement, binding its values through the given renderer.
     * @param s The statement to render.
     * @param r The renderer that owns the parameter numbering.
     * @return The SQL text, or an InvalidArgument error.
     */
    static Result<std::string> render(const Select& s, Renderer& r);

    /**
     * @brief Renders a row source: a table, optionally aliased, or a derived table.
     * @param src The row source.
     * @param r   The renderer that owns the parameter numbering.
     * @return The SQL text, or an InvalidArgument error.
     */
    static Result<std::string> source(const Source& src, Renderer& r);
};

/**
 * @brief Turns SQL fragments, values and subqueries into SQL text with named placeholders.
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
     * @brief Renders a condition, binding its values and rendering its subqueries.
     * @param expression The condition.
     * @return The SQL text, or an InvalidArgument error if the condition is invalid.
     */
    Result<std::string> expr(const Expr& expression) {
        if (const auto& err = ExprAccess::error(expression)) {
            return std::unexpected(invalid(*err));
        }
        const auto& pieces = ExprAccess::pieces(expression);
        if (pieces.empty()) {
            return std::unexpected(invalid("empty condition"));
        }
        std::string sql;
        for (const auto& piece : pieces) {
            if (const auto* text = std::get_if<std::string>(&piece)) {
                sql += *text;
            } else if (const auto* value = std::get_if<Value>(&piece)) {
                sql += bind(*value);
            } else {
                const auto& sub = std::get<std::shared_ptr<const Select>>(piece);
                auto rendered = SelectAccess::render(*sub, *this);
                if (!rendered) {
                    return std::unexpected(rendered.error());
                }
                sql += *rendered;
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

Result<std::string> SelectAccess::source(const Source& src, Renderer& r) {
    if (src.subquery) {
        if (!src.alias || src.alias->empty()) {
            return std::unexpected(invalid("a derived table requires an alias"));
        }
        auto inner = render(*src.subquery, r);
        if (!inner) {
            return std::unexpected(inner.error());
        }
        return "(" + *inner + ") AS " + quoteIdentifier(*src.alias);
    }
    if (src.name.empty()) {
        return std::unexpected(invalid("table name is empty"));
    }
    std::string out = quoteIdentifier(src.name);
    if (src.alias) {
        if (src.alias->empty()) {
            return std::unexpected(invalid("table alias is empty"));
        }
        out += " AS " + quoteIdentifier(*src.alias);
    }
    return out;
}

Result<std::string> SelectAccess::render(const Select& s, Renderer& r) {
    std::string sql = "SELECT ";
    if (s.columns_.empty()) {
        sql += "*";
    }
    for (std::size_t i = 0; i < s.columns_.size(); ++i) {
        const Column& column = s.columns_[i];
        if (const auto& err = ColumnAccess::error(column)) {
            return std::unexpected(invalid(*err));
        }
        if (i > 0) {
            sql += ", ";
        }
        sql += ColumnAccess::ref(column);
        if (const auto& alias = ColumnAccess::alias(column)) {
            if (alias->empty()) {
                return std::unexpected(invalid("column alias is empty"));
            }
            sql += " AS " + quoteIdentifier(*alias);
        }
    }

    auto from = source(s.from_, r);
    if (!from) {
        return std::unexpected(from.error());
    }
    sql += " FROM " + *from;

    for (const auto& join : s.joins_) {
        auto target = source(join.source, r);
        if (!target) {
            return std::unexpected(target.error());
        }
        auto on = r.expr(join.on);
        if (!on) {
            return std::unexpected(on.error());
        }
        const char* keyword = join.kind == JoinKind::Inner ? " INNER JOIN " : " LEFT JOIN ";
        sql += keyword + *target + " ON " + *on;
    }

    auto where = renderConditions(r, s.where_);
    if (!where) {
        return std::unexpected(where.error());
    }
    if (!where->empty()) {
        sql += " WHERE " + *where;
    }

    for (std::size_t i = 0; i < s.groupBy_.size(); ++i) {
        if (const auto& err = ColumnAccess::error(s.groupBy_[i])) {
            return std::unexpected(invalid(*err));
        }
        sql += (i == 0 ? " GROUP BY " : ", ") + ColumnAccess::ref(s.groupBy_[i]);
    }

    auto having = renderConditions(r, s.having_);
    if (!having) {
        return std::unexpected(having.error());
    }
    if (!having->empty()) {
        sql += " HAVING " + *having;
    }

    for (std::size_t i = 0; i < s.order_.size(); ++i) {
        const Column& column = s.order_[i].first;
        if (const auto& err = ColumnAccess::error(column)) {
            return std::unexpected(invalid(*err));
        }
        sql += i == 0 ? " ORDER BY " : ", ";
        sql += ColumnAccess::ref(column);
        sql += s.order_[i].second == Order::Ascending ? " ASC" : " DESC";
    }

    if (s.limit_ && *s.limit_ < 0) {
        return std::unexpected(invalid("LIMIT must not be negative"));
    }
    if (s.offset_ && *s.offset_ < 0) {
        return std::unexpected(invalid("OFFSET must not be negative"));
    }
    if (s.offset_ && !s.limit_) {
        return std::unexpected(invalid("OFFSET requires LIMIT"));
    }
    if (s.limit_) {
        sql += " LIMIT " + std::to_string(*s.limit_);
    }
    if (s.offset_) {
        sql += " OFFSET " + std::to_string(*s.offset_);
    }
    return sql;
}

} // namespace detail

// ---------------------------------------------------------------------------
// Select
// ---------------------------------------------------------------------------

Select::Select(const Table& from) : from_{from.name(), from.alias(), nullptr} {}

Select::Select(detail::Source from) : from_(std::move(from)) {}

Select Select::fromSubquery(const Select& sub, std::string alias) {
    return Select(detail::Source{"", std::move(alias), std::make_shared<const Select>(sub)});
}

Select& Select::columns(std::initializer_list<Column> cols) {
    columns_.assign(cols.begin(), cols.end());
    return *this;
}

Select& Select::innerJoin(const Table& other, Expr on) {
    joins_.push_back(detail::JoinSpec{detail::JoinKind::Inner,
                                      detail::Source{other.name(), other.alias(), nullptr}, std::move(on)});
    return *this;
}

Select& Select::innerJoin(const Select& sub, std::string alias, Expr on) {
    joins_.push_back(detail::JoinSpec{detail::JoinKind::Inner,
                                      detail::Source{"", std::move(alias), std::make_shared<const Select>(sub)},
                                      std::move(on)});
    return *this;
}

Select& Select::leftJoin(const Table& other, Expr on) {
    joins_.push_back(detail::JoinSpec{detail::JoinKind::Left,
                                      detail::Source{other.name(), other.alias(), nullptr}, std::move(on)});
    return *this;
}

Select& Select::leftJoin(const Select& sub, std::string alias, Expr on) {
    joins_.push_back(detail::JoinSpec{detail::JoinKind::Left,
                                      detail::Source{"", std::move(alias), std::make_shared<const Select>(sub)},
                                      std::move(on)});
    return *this;
}

Select& Select::where(Expr condition) {
    where_.push_back(std::move(condition));
    return *this;
}

Select& Select::groupBy(std::initializer_list<Column> cols) {
    groupBy_.assign(cols.begin(), cols.end());
    return *this;
}

Select& Select::having(Expr condition) {
    having_.push_back(std::move(condition));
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
    detail::Renderer renderer;
    auto sql = detail::SelectAccess::render(*this, renderer);
    if (!sql) {
        return std::unexpected(sql.error());
    }
    return Statement{std::move(*sql), renderer.takeParams()};
}

// ---------------------------------------------------------------------------
// Insert
// ---------------------------------------------------------------------------

Insert::Insert(const Table& into) : table_(into.name()) {}

Insert& Insert::values(const Record& record) {
    const auto& columns = record.columns();
    for (std::size_t i = 0; i < record.size(); ++i) {
        values_.emplace_back(columns[i], record.value(i));
    }
    return *this;
}

Result<Statement> Insert::build() const {
    auto into = tableRef(table_);
    if (!into) {
        return std::unexpected(into.error());
    }
    if (values_.empty()) {
        return std::unexpected(invalid("INSERT without values: call set() at least once"));
    }

    detail::Renderer renderer;
    std::string columns;
    std::string placeholders;
    for (std::size_t i = 0; i < values_.size(); ++i) {
        if (values_[i].first.empty()) {
            return std::unexpected(invalid("column name is empty"));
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

Update& Update::values(const Record& record) {
    const auto& columns = record.columns();
    for (std::size_t i = 0; i < record.size(); ++i) {
        assignments_.emplace_back(columns[i], record.value(i));
    }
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

    detail::Renderer renderer;
    std::string sql = "UPDATE " + *target + " SET ";
    for (std::size_t i = 0; i < assignments_.size(); ++i) {
        if (assignments_[i].first.empty()) {
            return std::unexpected(invalid("column name is empty"));
        }
        if (i > 0) {
            sql += ", ";
        }
        sql += detail::quoteIdentifier(assignments_[i].first) + " = " + renderer.bind(assignments_[i].second);
    }

    auto conditions = detail::renderConditions(renderer, where_);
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

    detail::Renderer renderer;
    std::string sql = "DELETE FROM " + *source;
    auto conditions = detail::renderConditions(renderer, where_);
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

Table Table::as(std::string alias) const {
    Table copy = *this;
    copy.alias_ = std::move(alias);
    return copy;
}

Column Table::column(std::string column) const {
    return Column(alias_ ? *alias_ : name_, std::move(column));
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
