#include "../../tools/scene_chunk_cook.h"
#include "test.h"

using namespace amr::vita;
using namespace amr::vita::chunk;

TEST(scene_chunk_seams_use_all_and_only_resident_neighbours) {
    std::map<std::string, Chunk> chunks;
    chunks["Hall"].scene.vertices = {{0, 0, 1}, {0, 0, 1}, {1, 0, 1}, {2, 0, 1}};
    chunks["Court"].scene.vertices = {{0, 0, 1}, {1, 0, 1}};
    chunks["Roof"].scene.vertices = {{2, 0, 1}};
    lock_seams(chunks, {{"Hall"}, {"Roof", "Court"}, {"Court", "Hall"}});
    CHECK((chunks.at("Hall").seams == std::vector<uint8_t>{1, 1, 1, 0}));
    CHECK((chunks.at("Court").seams == std::vector<uint8_t>{1, 1}));
    CHECK(!chunks.at("Roof").seams[0]);
    lock_seams(chunks, {{"Roof", "Hall"}});
    CHECK((chunks.at("Hall").seams == std::vector<uint8_t>{0, 0, 0, 1}));
    CHECK(chunks.at("Roof").seams[0]);
}

TEST(scene_chunk_cost_charges_one_copy_per_shared_texture) {
    std::map<std::string, Chunk> chunks;
    auto& a = chunks["A"];
    a.scene.vertices.resize(4);
    a.scene.indices.resize(6);
    a.scene.textures = {"tile", "chart1"};
    a.lights.insert("chart1");
    a.lod_bytes = 24;
    auto& b = chunks["B"];
    b.scene.vertices.resize(3);
    b.scene.indices.resize(3);
    b.scene.textures = {"tile", "chart2"};
    b.lights.insert("chart2");
    b.lod_bytes = 12;
    auto c = cost({"A", "B"}, chunks, {{"tile", 128}, {"chart1", 256}, {"chart2", 512}});
    CHECK(c.vertices == 7 * 24);
    CHECK(c.indices == 18);
    CHECK(c.textures == 128);
    CHECK(c.lightmaps == 768);
    CHECK(c.cdram() == 914);
    CHECK(c.lod == 36);
}

TEST(scene_chunk_remaps_local_indices_and_bindings) {
    SceneData src;
    src.vertices = {{0, 0, 0}, {1, 0, 0}, {2, 0, 0}, {3, 0, 0}};
    src.indices = {0, 0, 0, 1, 0, 2};
    src.textures = {"unused", "wall"};
    src.materials.resize(2);
    src.materials[1].texture_index = 1;
    src.bindings.resize(3);
    src.bindings[2].level = "Room";
    SceneDraw d;
    d.first_vertex = 1;
    d.first_index = 3;
    d.vertex_count = d.index_count = 3;
    d.material_index = 1;
    d.binding_index = 2;
    Extract piece;
    piece.append(src, d);
    piece.append(src, d);
    const auto& scene = piece.chunk.scene;
    CHECK(scene.vertices.size() == 6 && scene.vertices[0].x == 1);
    CHECK(scene.indices.size() == 6 && scene.indices[3] == 1);
    CHECK(scene.textures.size() == 1 && scene.textures[0] == "wall");
    CHECK(scene.materials.size() == 1 && scene.materials[0].texture_index == 0);
    CHECK(scene.bindings.size() == 1 && scene.bindings[0].level == "Room");
    CHECK(scene.draws[0].first_vertex == 0 && scene.draws[0].first_index == 0);
    CHECK(scene.draws[1].first_vertex == 3 && scene.draws[1].first_index == 3);
    CHECK(scene.draws[1].material_index == 0 && scene.draws[1].binding_index == 0);
}

// The game swaps a look in for its material, so a level needs both, and the name must give the new slot.
TEST(scene_chunk_keeps_the_looks_of_a_material) {
    SceneData src;
    src.vertices = {{0, 0, 0}, {1, 0, 0}, {2, 0, 0}};
    src.indices = {0, 1, 2};
    src.textures = {"wall", "dark", "lit", "other"};
    MeMaterialLook look;
    look.scalars = {{"lightup", 1, 0}};
    auto add = [&](const std::string& name, int texture) {
        auto& m = src.materials.emplace_back();
        m.name = name;
        m.texture_index = texture;
    };
    add("Wall", 0);
    add("Button", 1);
    add(look.name("Button", 1), 2);
    add(look.name("Lamp", 0), 3);
    SceneDraw d;
    d.vertex_count = d.index_count = 3;
    d.material_index = 1;
    Extract piece;
    piece.append(src, d);
    d.material_index = 0;
    piece.append(src, d);
    piece.append(src, d);
    const auto& scene = piece.chunk.scene;
    CHECK((scene.textures == std::vector<std::string>{"dark", "lit", "wall"}));
    CHECK_EQ(scene.materials.size(), 3u);
    CHECK(scene.materials[1].name == "Button@0:lightup=1/0");
    CHECK_EQ(scene.materials[1].texture_index, 1);
    CHECK_EQ(scene.draws[0].material_index, 0);
    CHECK_EQ(scene.draws[1].material_index, 2);
    CHECK_EQ(scene.draws[2].material_index, 2);
}
