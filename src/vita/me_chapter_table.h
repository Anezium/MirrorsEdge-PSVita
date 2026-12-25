#pragma once

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <string>

#include "core/me_campaign.h"

namespace amr {
// Reads the level sets of one described chapter from its table on the card, with the parser of the host tools
// (docs/engine/format-live-level-sets.md). Returns false when there is no file, and then nothing changes. Throws when the
// file cannot be used: a chapter with such a file is not complete without it.
inline bool read_chapter_table(const std::string& path, const std::string& id) {
    if (auto* probe = std::fopen(path.c_str(), "rb")) std::fclose(probe);
    else if (errno == ENOENT) return false;
    else throw std::runtime_error(std::string("cannot open it: ") + std::strerror(errno));
    std::ifstream table(path, std::ios::binary);
    if (!table) throw std::runtime_error("cannot open it");
    const auto has_sets = [&] {
        const auto* spec = campaign::chapter_for_id(id);
        return spec && !(spec->live_sets.empty() && spec->loads.empty() && spec->streaming_volumes.empty());
    };
    if (has_sets()) throw std::runtime_error("the level sets are already known");
    campaign::add_chapters(table);
    // The parser passes over a table that does not list the levels of the chapter as the program does.
    if (!has_sets()) throw std::runtime_error("no level set for the levels of " + id);
    return true;
}
}  // namespace amr
