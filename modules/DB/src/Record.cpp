/**
 * @file Record.cpp
 * @brief Implementation of Record and toRecords().
 */
#include "TK4CPP/DB/Record.h"

#include <algorithm>

namespace TK4CPP::DB {

const std::vector<std::string>& Record::columns() const noexcept {
    static const std::vector<std::string> none;
    return names_ ? *names_ : none;
}

std::optional<std::size_t> Record::indexOf(std::string_view column) const noexcept {
    if (!names_) {
        return std::nullopt;
    }
    const auto it = std::find(names_->begin(), names_->end(), column);
    if (it == names_->end()) {
        return std::nullopt;
    }
    return static_cast<std::size_t>(it - names_->begin());
}

void Record::ensureOwnColumns() {
    if (!names_) {
        names_ = std::make_shared<std::vector<std::string>>();
    } else if (names_.use_count() > 1) {
        names_ = std::make_shared<std::vector<std::string>>(*names_);
    }
}

Params Record::toParams() const {
    Params params;
    const auto& cols = columns();
    for (std::size_t i = 0; i < values_.size(); ++i) {
        params.emplace(cols[i], values_[i]);
    }
    return params;
}

std::vector<Record> toRecords(const ResultSet& rs) {
    auto names = std::make_shared<std::vector<std::string>>(rs.columns);
    std::vector<Record> records;
    records.reserve(rs.rows.size());
    for (const auto& row : rs.rows) {
        records.push_back(Record(names, row));
    }
    return records;
}

} // namespace TK4CPP::DB
