/**
 * @file SociBackend.cpp
 * @brief Soci implementation of TK4CPP::DB::IConnection (compiled when TK4CPP_DB_BACKEND=SOCI).
 * @details Soci is linked statically and privately; no Soci type appears in a public header.
 *          The SQLite3 driver is registered explicitly because Soci's static drivers are not
 *          discovered at run time. Only the SQLite3 driver is compiled in at present.
 *          Prepared statements are cached per connection: a statement is reused when the same SQL is
 *          run again with parameters of the same names and types.
 */
#include "../Backend.h"

#include <cctype>
#include <cstddef>
#include <ctime>
#include <deque>
#include <exception>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

#include <soci/soci.h>
#include <soci/sqlite3/soci-sqlite3.h>
#include <sqlite3.h>
#include "TK4CPP/DB/Features.h"
#if TK4CPP_DB_HAS_POSTGRESQL
#include <soci/postgresql/soci-postgresql.h>
#endif

namespace TK4CPP::DB::detail {
namespace {

/**
 * @brief Maximum number of prepared statements kept per connection.
 * @details When the cache is full it is emptied entirely; statements are cheap to prepare again.
 */
constexpr std::size_t kMaxCachedStatements = 64;

/**
 * @brief Overload helper for std::visit.
 * @tparam Ts Lambda types.
 */
template <class... Ts>
struct Overloaded : Ts... {
    using Ts::operator()...;
};

/** @brief Registers the Soci drivers once per process. */
void ensureDriversRegistered() {
    static std::once_flag once;
    std::call_once(once, [] {
        soci::register_factory_sqlite3();
#if TK4CPP_DB_HAS_POSTGRESQL
        soci::register_factory_postgresql();
#endif
    });
}

/**
 * @brief Storage for one bound parameter.
 * @details Soci keeps references to the bound variables until the statement is executed, so they live in
 *          a std::deque (element addresses stay valid when it grows) owned by a cached statement.
 */
struct ParamHolder {
    long long integer = 0;
    double real = 0.0;
    std::string text;
    soci::indicator indicator = soci::i_ok;
    std::unique_ptr<soci::blob> blob;  ///< Storage of a Blob parameter; created on first use.
};

/**
 * @brief Binds one named parameter to the statement with an explicit, typed use-element.
 * @details The type of the use-element is the type of @p value, so the statement is only reusable for
 *          values of the same type; see statementKey().
 * @param st The prepared statement.
 * @param name Parameter name without the colon.
 * @param value The value whose alternative selects the bound type.
 * @param h Storage that must outlive the execution of @p st.
 */
void bindParam(soci::statement& st, soci::session& session, const std::string& name, const Value& value,
               ParamHolder& h) {
    std::visit(Overloaded{
                   [&](std::monostate) { st.exchange(soci::use(h.integer, h.indicator, name)); },
                   [&](std::int64_t) { st.exchange(soci::use(h.integer, h.indicator, name)); },
                   [&](double) { st.exchange(soci::use(h.real, h.indicator, name)); },
                   [&](const std::string&) { st.exchange(soci::use(h.text, h.indicator, name)); },
                   [&](const Blob&) {
                       h.blob = std::make_unique<soci::blob>(session);
                       st.exchange(soci::use(*h.blob, h.indicator, name));
                   },
               },
               value);
}

/**
 * @brief Copies one value into the storage bound to a parameter.
 * @param h Storage already bound to the statement.
 * @param value The new value; its alternative must match the one the statement was bound with.
 */
void storeValue(ParamHolder& h, const Value& value) {
    std::visit(Overloaded{
                   [&](std::monostate) { h.indicator = soci::i_null; },
                   [&](std::int64_t v) {
                       h.integer = static_cast<long long>(v);
                       h.indicator = soci::i_ok;
                   },
                   [&](double v) {
                       h.real = v;
                       h.indicator = soci::i_ok;
                   },
                   [&](const std::string& v) {
                       h.text = v;
                       h.indicator = soci::i_ok;
                   },
                   [&](const Blob& v) {
                       h.blob->trim(0);
                       if (!v.empty()) {
                           h.blob->append(v.data(), v.size());
                       }
                       h.indicator = soci::i_ok;
                   },
               },
               value);
}

/**
 * @brief Appends the names and types of the parameters to a cache key.
 * @param key The key under construction.
 * @param params Named parameters, in their (sorted) map order.
 */
void appendSignature(std::string& key, const Params& params) {
    for (const auto& [name, value] : params) {
        key += name;
        key += '\x1f';
        key += static_cast<char>('0' + value.index());
        key += '\x1e';
    }
}

/**
 * @brief Returns the native SQLite statement behind a Soci statement.
 * @details Used only to read the SQLite type of the current row: Soci reports columns and expressions
 *          without a declared type (such as COUNT(*)) as text, which hides whether SQLite stored an
 *          integer, a real or a string.
 * @param st The Soci statement, after define_and_bind().
 * @return The native handle, or nullptr if the statement does not belong to the SQLite3 backend.
 */
sqlite3_stmt* nativeStatement(soci::statement& st) {
    auto* backend = dynamic_cast<soci::sqlite3_statement_backend*>(st.get_backend());
    return backend ? reinterpret_cast<sqlite3_stmt*>(backend->stmt_) : nullptr;
}

/**
 * @brief Checks that every `:name` placeholder of an SQL text has a value (engines without a native SQLite handle).
 * @details Same guarantee as checkParametersBound(), but read from the SQL text, because only SQLite exposes its
 *          placeholders. Text inside single or double quotes and PostgreSQL casts (`::`) are skipped.
 * @param sql The SQL text.
 * @param params The named parameters the statement will be run with.
 * @throws std::runtime_error naming the first placeholder without a value.
 */
void checkNamedPlaceholders(std::string_view sql, const Params& params) {
    auto isIdentStart = [](char c) { return std::isalpha(static_cast<unsigned char>(c)) || c == '_'; };
    auto isIdent = [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; };
    char quote = '\0';
    for (std::size_t i = 0; i < sql.size(); ++i) {
        const char c = sql[i];
        if (quote != '\0') {
            if (c == quote) {
                quote = '\0';   // a doubled quote ('') re-enters the literal on the next character
            }
            continue;
        }
        if (c == '\'' || c == '"') {
            quote = c;
        } else if (c == ':' && i + 1 < sql.size() && sql[i + 1] == ':') {
            ++i;                 // PostgreSQL cast, not a placeholder
        } else if (c == ':' && i + 1 < sql.size() && isIdentStart(sql[i + 1])) {
            std::size_t end = i + 1;
            while (end < sql.size() && isIdent(sql[end])) {
                ++end;
            }
            const std::string_view name = sql.substr(i + 1, end - i - 1);
            if (params.find(name) == params.end()) {
                throw std::runtime_error(std::string("missing value for parameter :") + std::string(name));
            }
            i = end - 1;
        }
    }
}

/**
 * @brief Checks that every placeholder of a freshly prepared statement has a value.
 * @details Soci leaves an unbound placeholder NULL without reporting it, so a missing parameter would
 *          silently change the meaning of the statement. Only `:name` placeholders are accepted.
 * @param native The native SQLite statement, or nullptr when it is not available (then nothing is checked).
 * @param params The named parameters the statement will be run with.
 * @throws std::runtime_error naming the first placeholder without a value, or the unsupported kind.
 */
void checkParametersBound(sqlite3_stmt* native, const Params& params) {
    if (!native) {
        return;
    }
    const int count = sqlite3_bind_parameter_count(native);
    for (int i = 1; i <= count; ++i) {
        const char* name = sqlite3_bind_parameter_name(native, i);
        if (!name || name[0] != ':') {
            throw std::runtime_error("unsupported placeholder: only :name placeholders are accepted");
        }
        if (params.find(std::string_view(name + 1)) == params.end()) {
            throw std::runtime_error(std::string("missing value for parameter ") + name);
        }
    }
}

/**
 * @brief Converts one cell of a Soci row into a Value.
 * @details The storage class reported by SQLite decides the type of the value, not the type Soci
 *          derived when the statement was prepared: after a schema change a statement can be prepared
 *          against the old declared types (see SociConnection::dropStaleStatements()), and then Soci's
 *          type would read a text value as 0. Date columns keep Soci's conversion, which formats them as
 *          `YYYY-MM-DD HH:MM:SS`. Without a native handle Soci's own types are used.
 * @param row The row currently fetched.
 * @param index Zero-based column index.
 * @param native The native SQLite statement positioned on @p row, or nullptr.
 * @return The cell as a Value; NULL cells become std::monostate.
 */
Value cellToValue(const soci::row& row, std::size_t index, sqlite3_stmt* native) {
    const soci::data_type declared = row.get_properties(index).get_data_type();
    if (native && declared != soci::dt_date) {
        const int column = static_cast<int>(index);
        switch (sqlite3_column_type(native, column)) {
            case SQLITE_NULL:
                return std::monostate{};
            case SQLITE_INTEGER:
                return static_cast<std::int64_t>(sqlite3_column_int64(native, column));
            case SQLITE_FLOAT:
                return sqlite3_column_double(native, column);
            case SQLITE_BLOB: {
                const auto* bytes = static_cast<const std::byte*>(sqlite3_column_blob(native, column));
                const int size = sqlite3_column_bytes(native, column);
                return bytes ? Blob(bytes, bytes + size) : Blob{};
            }
            default: {  // SQLITE_TEXT: the bytes as stored
                const auto* bytes = static_cast<const char*>(sqlite3_column_blob(native, column));
                const int size = sqlite3_column_bytes(native, column);
                return bytes ? std::string(bytes, static_cast<std::size_t>(size)) : std::string{};
            }
        }
    }
    if (row.get_indicator(index) == soci::i_null) {
        return std::monostate{};
    }
    switch (declared) {
        case soci::dt_integer:
        case soci::dt_long_long:
            return static_cast<std::int64_t>(row.get<long long>(index));
        case soci::dt_unsigned_long_long:
            return static_cast<std::int64_t>(row.get<unsigned long long>(index));
        case soci::dt_double:
            return row.get<double>(index);
        case soci::dt_date: {
            const std::tm tm = row.get<std::tm>(index);
            char buffer[32];
            std::strftime(buffer, sizeof buffer, "%Y-%m-%d %H:%M:%S", &tm);
            return std::string(buffer);
        }
        case soci::dt_string:
        default:
            return row.get<std::string>(index);
    }
}

/**
 * @brief A prepared statement kept for reuse, together with the storage its bindings point to.
 * @details Soci binds the parameters to the addresses of @c holders and the output to @c row, so all three
 *          are owned here, next to the statement, and their addresses stay valid while the entry lives.
 *          Declaration order matters: @c st is destroyed first, so it never outlives what it refers to.
 */
struct CachedStatement {
    /**
     * @brief Prepares and binds a statement.
     * @param session The session that owns the statement; it must outlive the entry.
     * @param sql The SQL text with named placeholders.
     * @param params Named parameters, bound in their map order.
     * @param withRow True when the statement returns rows and must be bound to @c row.
     * @throws soci::soci_error if the statement cannot be prepared or bound.
     */
    CachedStatement(soci::session& session, std::string_view sql, const Params& params, bool withRow)
        : st(session) {
        st.prepare(std::string(sql));
        if (sqlite3_stmt* native = nativeStatement(st)) {
            checkParametersBound(native, params);
        } else {
            checkNamedPlaceholders(sql, params);
        }
        for (const auto& [name, value] : params) {
            ParamHolder& h = holders.emplace_back();
            bindParam(st, session, name, value, h);
            storeValue(h, value);
        }
        if (withRow) {
            st.exchange(soci::into(row));
        }
        st.define_and_bind();
    }

    soci::statement st;
    std::deque<ParamHolder> holders;
    soci::row row;
};

/**
 * @brief IConnection implemented on top of a soci::session.
 */
class SociConnection final : public IConnection {
public:
    /**
     * @brief Takes ownership of an already connected session.
     * @param session The connected session.
     */
    explicit SociConnection(std::unique_ptr<soci::session> session)
        : session_(std::move(session)),
          sqlite_(dynamic_cast<soci::sqlite3_session_backend*>(session_->get_backend()) != nullptr) {}

    ~SociConnection() override { close(); }

    [[nodiscard]] bool isOpen() const noexcept override { return session_ != nullptr; }

    void close() noexcept override {
        if (session_) {
            // Statements refer to the session, so they go first.
            cache_.clear();
            try {
                session_->close();
            } catch (...) {
                // Closing must not throw; the session is discarded either way.
            }
            session_.reset();
        }
    }

    [[nodiscard]] Result<std::int64_t> execute(std::string_view sql, const Params& params) override {
        if (!isOpen()) {
            return std::unexpected(notConnected());
        }
        try {
            CachedStatement& cs = statementFor(false, sql, params);
            cs.st.execute(true);
            return static_cast<std::int64_t>(cs.st.get_affected_rows());
        } catch (const std::exception& e) {
            cache_.clear();
            return std::unexpected(Error{ErrorCode::QueryFailed, e.what()});
        }
    }

    [[nodiscard]] Result<ResultSet> query(std::string_view sql, const Params& params) override {
        if (!isOpen()) {
            return std::unexpected(notConnected());
        }
        try {
            dropStaleStatements();
            CachedStatement& cs = statementFor(true, sql, params);

            // execute(true) runs the statement and fetches the first row into 'row', which also defines
            // the column metadata; it returns false when the result set is empty.
            ResultSet result;
            sqlite3_stmt* native = nativeStatement(cs.st);
            bool hasRow = cs.st.execute(true);
            for (std::size_t i = 0; i < cs.row.size(); ++i) {
                result.columns.push_back(cs.row.get_properties(i).get_name());
            }
            while (hasRow) {
                std::vector<Value> cells;
                cells.reserve(cs.row.size());
                for (std::size_t i = 0; i < cs.row.size(); ++i) {
                    cells.push_back(cellToValue(cs.row, i, native));
                }
                result.rows.push_back(std::move(cells));
                hasRow = cs.st.fetch();
            }
            return result;
        } catch (const std::exception& e) {
            cache_.clear();
            return std::unexpected(Error{ErrorCode::QueryFailed, e.what()});
        }
    }

    [[nodiscard]] Result<void> beginTransaction() override {
        return transactionStep([this] { session_->begin(); });
    }

    [[nodiscard]] Result<void> commit() override {
        return transactionStep([this] { session_->commit(); });
    }

    [[nodiscard]] Result<void> rollback() override {
        return transactionStep([this] { session_->rollback(); });
    }

private:
    /** @brief Error returned by every operation on a closed connection. */
    static Error notConnected() {
        return Error{ErrorCode::NotConnected, "the connection is closed"};
    }

    /**
     * @brief Returns the cached statement for this SQL and parameter signature, preparing it if needed.
     * @details On a hit only the parameter values are copied in. On a miss the statement is prepared and
     *          bound; when the cache is full it is emptied first.
     * @param withRow True for query(), false for execute(): the two bind the output differently.
     * @param sql The SQL text.
     * @param params The named parameters.
     * @return The statement, valid until the next call that changes the cache.
     * @throws soci::soci_error if the statement cannot be prepared or bound.
     */
    CachedStatement& statementFor(bool withRow, std::string_view sql, const Params& params) {
        std::string key;
        key.reserve(sql.size() + 2 + params.size() * 16);
        key += withRow ? 'Q' : 'E';
        key += sql;
        key += '\x1d';
        appendSignature(key, params);

        if (auto it = cache_.find(key); it != cache_.end()) {
            std::size_t i = 0;
            for (const auto& [name, value] : params) {
                storeValue(it->second->holders[i++], value);
            }
            return *it->second;
        }
        if (cache_.size() >= kMaxCachedStatements) {
            cache_.clear();
        }
        auto entry = std::make_unique<CachedStatement>(*session_, sql, params, withRow);
        CachedStatement& ref = *entry;
        cache_.emplace(std::move(key), std::move(entry));
        return ref;
    }

    /**
     * @brief Empties the cache when the database schema changed since the statements were prepared.
     * @details A cached SELECT keeps the column types it was defined with, so after a DDL statement (on
     *          this connection or another one to the same database) it would read values with the old
     *          types. SQLite's schema_version changes with every schema change.
     */
    void dropStaleStatements() {
        if (!sqlite_) {
            return;   // other engines have no schema_version pragma; their errors clear the cache instead
        }
        const int version = readSchemaVersion();
        if (version != schemaVersion_) {
            cache_.clear();
            reloadSchema();
            schemaVersion_ = version;
        }
    }

    /**
     * @brief Makes SQLite reload the schema now, before the next statement is prepared.
     * @details SQLite reloads a changed schema lazily, when a statement that depends on it is stepped and
     *          fails with SQLITE_SCHEMA. A statement prepared before that step reads the column names and
     *          types of the old schema, so a `SELECT *` would miss a column added by another connection.
     *          Stepping a query on sqlite_master triggers the reload.
     */
    void reloadSchema() {
        sqlite3* db = nativeDb();
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(db, "SELECT COUNT(*) FROM sqlite_master", -1, &stmt, nullptr) != SQLITE_OK) {
            sqlite3_finalize(stmt);
            throw std::runtime_error("schema reload: cannot prepare a query on sqlite_master");
        }
        while (sqlite3_step(stmt) == SQLITE_ROW) {
        }
        sqlite3_finalize(stmt);
    }

    /**
     * @brief The native SQLite connection behind the Soci session.
     * @throws std::runtime_error if the session is not an SQLite session.
     */
    sqlite3* nativeDb() {
        auto* backend = dynamic_cast<soci::sqlite3_session_backend*>(session_->get_backend());
        if (!backend) {
            throw std::runtime_error("the session is not an SQLite session");
        }
        return reinterpret_cast<sqlite3*>(backend->conn_);
    }

    /**
     * @brief Reads PRAGMA schema_version through the native handle.
     * @details The statement is prepared on every call. A statement prepared once keeps returning the
     *          schema cookie of the moment it was prepared, even after another connection changed the
     *          schema; only a fresh prepare reloads it. The statement is finalized at once, so no read
     *          lock is kept on the database file.
     * @return The current schema version.
     * @throws std::runtime_error if the statement cannot be prepared or read.
     */
    int readSchemaVersion() {
        sqlite3* db = nativeDb();
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(db, "PRAGMA schema_version", -1, &stmt, nullptr) != SQLITE_OK) {
            sqlite3_finalize(stmt);
            throw std::runtime_error("schema check: cannot prepare PRAGMA schema_version");
        }
        const bool row = sqlite3_step(stmt) == SQLITE_ROW;
        const int version = row ? sqlite3_column_int(stmt, 0) : -1;
        sqlite3_finalize(stmt);
        if (!row) {
            throw std::runtime_error("schema check: PRAGMA schema_version returned no row");
        }
        return version;
    }

    template <class Step>
    Result<void> transactionStep(Step step) {
        if (!isOpen()) {
            return std::unexpected(notConnected());
        }
        try {
            step();
            return {};
        } catch (const std::exception& e) {
            return std::unexpected(Error{ErrorCode::TransactionFailed, e.what()});
        }
    }

    /** @brief The session; declared before the cache so that the cache is destroyed first. */
    std::unique_ptr<soci::session> session_;

    /** @brief True when the session is SQLite3: only then the schema-cookie checks apply. */
    bool sqlite_ = false;

    /** @brief Prepared statements keyed by mode, SQL and parameter signature. */
    std::unordered_map<std::string, std::unique_ptr<CachedStatement>> cache_;

    /** @brief schema_version the cached statements were prepared under; -1 before the first check. */
    int schemaVersion_ = -1;
};

} // namespace

Result<std::unique_ptr<IConnection>> backendConnect(const ConnectionSettings& settings) {
    ensureDriversRegistered();
    try {
        auto session = std::make_unique<soci::session>(settings.driver, settings.parameters);
        return std::unique_ptr<IConnection>(new SociConnection(std::move(session)));
    } catch (const std::exception& e) {
        return std::unexpected(Error{ErrorCode::ConnectionFailed, e.what()});
    }
}

std::string_view backendName() noexcept {
    return "soci";
}

} // namespace TK4CPP::DB::detail
