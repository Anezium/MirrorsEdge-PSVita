#include <filesystem>
#include <fstream>
#include <vector>

#include "host/vsk_write.h"
#include "test.h"
#include "vita/alice_file.h"

using namespace amr;
using namespace amr::vita;

TEST(me_level_file_header_round_trip) {
    SkelMesh source;
    source.bones.resize(1);
    source.bones[0].name = "Hips";
    source.vertices.resize(3);
    for (int i = 0; i < 3; ++i) {
        source.vertices[size_t(i)].pos = {float(i), float(i == 1), 0};
        source.vertices[size_t(i)].weight[0] = 255;
    }
    source.indices = {0, 1, 2};
    source.sections = {{nullptr, 0, 0, 3}};
    source.bounds_radius = 7;
    const auto file = (std::filesystem::temp_directory_path() / "me_level_file.vsk").string();
    CHECK(alice_level_file("characters/cop-patrol.vsk", 2) == "characters/cop-patrol.l2.vsk");
    std::string error;
    AliceMesh plain, light;
    CHECK(write_vita_mesh(source, {{"m"}}, file, &error));
    CHECK(load_alice_mesh(file, &plain, &error));
    CHECK_EQ(plain.levels, 0);
    CHECK_EQ(plain.bounds_radius, 0.f);
    // Nothing moves in the file of a mesh without levels: the spare words stay zero.
    std::ifstream in(file, std::ios::binary);
    std::vector<char> bytes(112);
    in.read(bytes.data(), 112);
    in.close();
    for (size_t i = 92; i < 112; ++i) CHECK_EQ(int(bytes[i]), 0);
    CHECK(write_vita_mesh(source, {{"m"}}, file, &error, {1, 3, .3f, .02f}));
    CHECK(load_alice_mesh(file, &light, &error));
    CHECK_EQ(light.level, 1);
    CHECK_EQ(light.levels, 3);
    CHECK_EQ(light.rule.factor, .3f);
    CHECK_EQ(light.rule.hysteresis, .02f);
    CHECK_EQ(light.bounds_radius, 7.f);
    CHECK_EQ(light.vertices.size(), plain.vertices.size());
    std::filesystem::remove(file);
}
