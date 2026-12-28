// The console refuses a program that is loaded for the other stage, and then no level starts. No host play loads one,
// so the host reads the calls and the first bytes of the compiled programs.
#include "test.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <regex>
#include <string>

namespace {
std::string whole(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), {}};
}
// "tex_v" is a vertex program. "tex_f", "tex_lit_f_lean" are pixel programs. 0: the name says nothing.
char stage(const std::string& name) {
    std::smatch m;
    return std::regex_search(name, m, std::regex("_([vf])(_|$)")) ? m[1].str()[0] : 0;
}
}

TEST(shader_calls_name_the_stage_of_the_program) {
    const std::filesystem::path root = AMR_SOURCE_DIR;
    const std::regex call("load_program\\(([^;]*?),\\s*\"app0:shaders\"\\s*,\\s*([^,]+?)\\s*,"), text("\"([a-z0-9_]+)\"");
    int named = 0, tables = 0;
    for (const auto& entry : std::filesystem::directory_iterator(root / "src/vita")) {
        if (entry.path().extension() != ".cpp") continue;
        const std::string source = whole(entry.path());
        for (std::sregex_iterator it(source.begin(), source.end(), call), end; it != end; ++it) {
            const std::string names = (*it)[1], vertex = (*it)[2];
            int here = 0;
            for (std::sregex_iterator n(names.begin(), names.end(), text); n != end; ++n) {
                const std::string name = (*n)[1];
                const char want = stage(name);
                if (!want) continue;  // a word that is compared, as in grade_mode_ == "off"
                ++here;
                const bool right = vertex == (want == 'v' ? "true" : "false");
                if (!right) std::printf("    %s loads %s with vertex = %s\n", entry.path().filename().c_str(), name.c_str(), vertex.c_str());
                CHECK(right);
                CHECK(std::filesystem::exists(root / "shaders" / (name + ".gxp")));
            }
            ++(here ? named : tables);
        }
    }
    std::printf("    %d calls with a name, %d that take it from a table\n", named, tables);
    CHECK(named > 30);
}

// The player of the console gives two planes, NV12. Read as three, a blue film was grey with stripes. No host plays one.
TEST(shader_reads_the_picture_of_a_film_as_two_planes) {
    const std::string source = whole(std::filesystem::path(AMR_SOURCE_DIR) / "src/vita/me_film_gxm.cpp");
    const std::string call = "sceGxmTextureInitLinear(&picture_, info.pData, ", format = "SCE_GXM_TEXTURE_FORMAT_YVU420P2_CSC0,";
    const auto at = source.find(call);
    CHECK(at != std::string::npos && source.compare(at + call.size(), format.size(), format) == 0);
}

TEST(shader_programs_are_of_the_stage_in_their_name) {
    int seen = 0;
    for (const auto& entry : std::filesystem::directory_iterator(std::filesystem::path(AMR_SOURCE_DIR) / "shaders")) {
        if (entry.path().extension() != ".gxp") continue;
        const std::string name = entry.path().stem().string(), bytes = whole(entry.path());
        CHECK(bytes.size() > 24 && bytes.compare(0, 4, std::string("GXP\0", 4)) == 0);
        if (bytes.size() <= 24) continue;
        const char is = bytes[20] & 1 ? 'f' : 'v';  // the lowest bit of the program's flags
        if (stage(name) != is) std::printf("    %s is a program of stage %c\n", name.c_str(), is);
        CHECK_EQ(stage(name), is);
        ++seen;
    }
    CHECK(seen > 100);
}

// The card has no moving_surfaces.flag and no distortion.flag. A level with water was refused without them.
TEST(shader_water_asks_for_no_switch_of_the_card) {
    const std::string source = whole(std::filesystem::path(AMR_SOURCE_DIR) / "src/vita/render.cpp");
    const auto from = source.find("bool Renderer::make_material_shaders("), to = source.find("\n}\n", from);
    CHECK(from != std::string::npos && to != std::string::npos);
    const std::string body = source.substr(from, to - from);
    CHECK(body.find("->water") != std::string::npos);
    for (const char* word : {"!moving_surfaces", "!distortion", "!scene_target_"}) CHECK(body.find(word) == std::string::npos);
    CHECK(source.find("SurfaceEffect::pass(distortion || (water_.vs && water_bends),") != std::string::npos);
}
