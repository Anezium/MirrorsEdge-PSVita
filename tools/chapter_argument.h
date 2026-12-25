#pragma once

#include <fstream>
#include <stdexcept>
#include <string>

#include "core/me_campaign.h"

namespace amr::campaign {

// "--chapters FILE" as the first option of a tool: the chapters of a table of tools/me_chapter_table.py.
inline void take_chapter_table(int& argc, char**& argv) {
    if (argc < 3 || std::string(argv[1]) != "--chapters") return;
    std::ifstream table(argv[2]);
    if (!table) throw std::runtime_error(std::string("cannot read ") + argv[2]);
    const auto refused = add_chapters(table);
    // The chapters of the program win over the table. One that differs would be cooked from other levels than it says.
    if (!refused.empty()) throw std::runtime_error("the table and the program disagree about " + refused.front());
    argc -= 2;
    argv += 2;
}

} // namespace amr::campaign
