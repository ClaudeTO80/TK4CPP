/**
 * @file SociBackend.cpp
 * @brief Soci implementation of TK4CPP::DB::IConnection (compiled when TK4CPP_DB_BACKEND=SOCI).
 * @details Soci is linked statically and privately; no Soci type appears in a public header.
 *          The SQLite3 driver is registered explicitly because Soci's static drivers are not
 *          discovered at run time. Only the SQLite3 driver is compiled in at present.
 */
#include "../Backend.h"

#include <cstddef>
#include <ctime>
#include <deque>
#include <exception>
#include <mutex>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>

#include <soci/soci.h>
#include <soci/sqlite3/soci-sqlite3.h>

namespace TK4CPP::DB::detail {
namespace {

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
    std::call_once(once, [] { soci::register_factory_sqlite3(); });
}

/**
 * @brief Storage for one bound parameter.
 * @details Soci keeps references to the bound variables until the statement is executed, so they live in
 *          a std::deque (element addresses stay valid when it grows) owned by the calling function.
 */
struct ParamHolder {
    long long integer = 0;
    double real = 0.0;
    std::string text;
    soci::indicator indicator = soci::i_ok;
};

/**
 * @brief Binds every named parameter to the statement with explicit, typed use-elements.
 * @param st The prepared statement.
 * @param params Named parameters (keys without the colon).
 * @param holders Storage that must outlive the execution of @p st.
 */
void bindParams(soci::statement& st, const Params& params, std::deque<ParamHolder>& holders) {
    for (const auto& [name, value] : params) {
        ParamHolder& h = holders.emplace_back();
        std::visit(Overloaded{
                       [&](std::monostate) {
                           h.indicator = soci::i_null;
                           st.exchange(soci::use(h.integer, h.indicator, name));
                       },
                       [&](std::int64_t v) {
                           h.integer = static_cast<long long>(v);
                           st.exchange(soci::use(h.integer, h.indicator, name));
                       },
                       [&](double v) {
                           h.real = v;
                           st.exchange(soci::use(h.real, h.indicator, name));
                       },
                       [&](const std::string& v) {
                           h.text = v;
                           st.exchange(soci::use(h.text, h.indicator, name));
                       },
                   },
                   value);
    }
}

/**
 * @brief Converts one cell of a Soci row into a Value.
 * @param row The row currently fetched.
 * @param index Zero-based column index.
 * @return The cell as a Value; NULL cells become std::monostate.
 */
Value cellToValue(const soci::row& row, std::size_t index) {
    if (row.get_indicator(index) == soci::i_null) {
        return std::monostate{};
    }
    switch (row.get_properties(index).get_data_type()) {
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
 * @brief IConnection implemented on top of a soci::session.
 */
class SociConnection final : public IConnection {
public:
    /**
     * @brief Takes ownership of an already connected session.
     * @param session The connected session.
     */
    explicit SociConnection(std::unique_ptr<soci::session> session) : session_(std::move(session)) {}

    ~SociConnection() override { close(); }

    [[nodiscard]] bool isOpen() const noexcept override { return session_ != nullptr; }

    void close() noexcept override {
        if (session_) {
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
            std::deque<ParamHolder> holders;
            soci::statement st(*session_);
            st.prepare(std::string(sql));
            bindParams(st, params, holders);
            st.define_and_bind();
            st.execute(true);
            return static_cast<std::int64_t>(st.get_affected_rows());
        } catch (const std::exception& e) {
            return std::unexpected(Error{ErrorCode::QueryFailed, e.what()});
        }
    }

    [[nodiscard]] Result<ResultSet> query(std::string_view sql, const Params& params) override {
        if (!isOpen()) {
            return std::unexpected(notConnected());
        }
        try {
            // 'holders' and 'row' must outlive 'st': the statement keeps references to both.
            std::deque<ParamHolder> holders;
            soci::row row;
            soci::statement st(*session_);
            st.prepare(std::string(sql));
            bindParams(st, params, holders);
            st.exchange(soci::into(row));
            st.define_and_bind();

            // execute(true) runs the statement and fetches the first row into 'row', which also defines
            // the column metadata; it returns false when the result set is empty.
            ResultSet result;
            bool hasRow = st.execute(true);
            for (std::size_t i = 0; i < row.size(); ++i) {
                result.columns.push_back(row.get_properties(i).get_name());
            }
            while (hasRow) {
                std::vector<Value> cells;
                cells.reserve(row.size());
                for (std::size_t i = 0; i < row.size(); ++i) {
                    cells.push_back(cellToValue(row, i));
                }
                result.rows.push_back(std::move(cells));
                hasRow = st.fetch();
            }
            return result;
        } catch (const std::exception& e) {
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

    std::unique_ptr<soci::session> session_;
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
