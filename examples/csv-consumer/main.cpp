/// @file main.cpp
/// @brief Minimal consumer of the installed TK4CPP::CSV package.
/// @details Parses a small table, reads typed cells, edits columns and saves the result.

#include "TK4CPP/CSV/Table.h"

#include <cstdio>

namespace csv = TK4CPP::CSV;

/// @brief Program entry point.
/// @return 0 on success, 1 on parse failure, 2 on save failure, 3 on conversion failure.
int main() {
    auto table = csv::Table::parse("name,qty,price\nbolt,4,0.25\n");
    if (!table) {
        std::puts(table.error().message.c_str());
        return 1;
    }

    auto qty = table->as<int>(0, "qty");        // 4
    auto price = table->as<double>(0, "price"); // 0.25
    table->addColumn("total", "0");             // new column, filled with "0"
    table->renameColumn(0, "item");

    if (auto saved = table->save("stock.csv"); !saved) {  // written through a temporary file
        std::puts(saved.error().message.c_str());
        return 2;
    }
    return (qty && price) ? 0 : 3;
}
