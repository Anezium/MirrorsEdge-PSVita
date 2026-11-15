// src/vita is built into the Vita app, whose printf understands `%u`/`%d` but
// prints a literal "zu" for `%zu` and does not consume the argument (tonight's
// "game npc: manifest zu rows", "8/zu actors bound"). Keep the size_t formats
// out of the device sources: this test fails if `%z` comes back.
#include "test.h"

#include <cstdio>
#include <filesystem>
#include <string>

#ifndef AMR_SOURCE_DIR
#error "AMR_SOURCE_DIR must name the repository root for the format check"
#endif

namespace {

int scan(const std::filesystem::path& path) {
    std::FILE* f = std::fopen(path.string().c_str(), "rb");
    if (!f) return -1;
    std::string text;
    char buffer[4096];
    size_t got = 0;
    while ((got = std::fread(buffer, 1, sizeof buffer, f)) > 0) text.append(buffer, got);
    std::fclose(f);
    int hits = 0;
    for (size_t at = text.find("%z"); at != std::string::npos; at = text.find("%z", at + 2)) {
        std::fprintf(stderr, "%%z format in %s\n", path.string().c_str());
        ++hits;
    }
    return hits;
}

}  // namespace

TEST(vita_sources_have_no_size_t_printf_formats) {
    const std::filesystem::path root = std::string(AMR_SOURCE_DIR) + "/src/vita";
    int files = 0, hits = 0;
    CHECK(std::filesystem::is_directory(root));
    for (const auto& entry : std::filesystem::directory_iterator(root)) {
        if (!entry.is_regular_file()) continue;
        const std::string ext = entry.path().extension().string();
        if (ext != ".cpp" && ext != ".h") continue;
        ++files;
        const int found = scan(entry.path());
        CHECK(found >= 0);
        hits += found > 0 ? found : 0;
    }
    CHECK(files > 10);
    CHECK_EQ(hits, 0);
}
