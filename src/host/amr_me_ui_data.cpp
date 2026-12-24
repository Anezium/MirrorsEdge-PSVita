// What the data layer of the interface answers on the player's own files, for the comparison with the PC.
//   amr_me_ui_data texts <game folder> <language>    every localised text: file, section, key, text
#include <cstdio>
#include <set>
#include <string>

#include "core/config.h"

using namespace amr;

namespace {

std::string quoted(const std::string& text) {
    std::string out = "\"";
    for (const char c : text) {
        if (c == '"' || c == '\\') out += '\\';
        if (uint8_t(c) < 32) {
            char code[8];
            std::snprintf(code, sizeof code, "\\u%04x", c);
            out += code;
        } else {
            out += c;
        }
    }
    return out + '"';
}

int texts(const std::string& game, const std::string& language) {
    ConfigDb db;
    std::string error;
    if (!load_pc_config(game, language, &db, &error)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return 1;
    }
    for (const auto& file : db.files) {
        if (file.name.size() > 4 && NameTable::lower(file.name.substr(file.name.size() - 4)) == ".ini") continue;
        for (const auto& section : file.sections) {
            std::set<std::string> seen;
            for (const auto& key : section.keys)
                if (seen.insert(NameTable::lower(key.key)).second)
                    std::printf("[%s,%s,%s,%s]\n", quoted(file.stem).c_str(), quoted(section.name).c_str(),
                                quoted(key.key).c_str(),
                                quoted(localize(db, section.name, key.key, file.stem)).c_str());
        }
    }
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    const std::string command = argc > 1 ? argv[1] : "";
    if (command == "texts" && argc == 4) return texts(argv[2], argv[3]);
    std::fprintf(stderr, "usage: amr_me_ui_data texts <game folder> <language>\n");
    return 2;
}
