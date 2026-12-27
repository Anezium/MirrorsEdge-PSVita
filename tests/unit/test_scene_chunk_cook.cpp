#include "../../tools/chapter_argument.h"
#include "../../tools/level_budget.h"
#include "../../tools/scene_chunk_cook.h"
#include "temp_dir.h"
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

TEST(me_scene_chunk_packs_light_charts_without_losing_their_guards) {
    std::vector<Chart> charts;
    const auto add = [&](int w, int h) {
        Chart chart;
        chart.binding = charts.size();
        chart.x0 = chart.y0 = 0;
        chart.x1 = w;
        chart.y1 = h;
        charts.push_back(chart);
    };
    add(600,320);
    add(424,240);
    add(424,240);
    add(600,160);
    auto pages = pack_charts(charts);
    CHECK_EQ(pages.size(), 1u);
    CHECK_EQ(page_height(pages.at(0).height), 512);  // two shelves would need 1024
    unsigned state = 155;
    const auto dimension = [&] {
        state = 1664525u * state + 1013904223u;
        return int(state >> 24) + 4;
    };
    for (int i = 0; i < 80; ++i) {
        const int w = dimension(), h = dimension();
        add(w, h);
    }
    add(1024,1024);
    const auto original = charts;
    pages = pack_charts(charts);
    for (const auto& a : charts) {
        CHECK_EQ(a.width(), original.at(a.binding).width());
        CHECK_EQ(a.height(), original.at(a.binding).height());
        CHECK(a.left >= 0 && a.left + a.width() <= 1024);
        CHECK(a.top >= 0 && a.top + a.height() <= pages.at(a.page).height);
        for (const auto& b : charts) {
            if (a.page != b.page || a.binding == b.binding) continue;
            CHECK(a.left + a.width() <= b.left || b.left + b.width() <= a.left ||
                  a.top + a.height() <= b.top || b.top + b.height() <= a.top);
        }
    }
}

TEST(me_scene_chunk_splits_only_when_rounded_light_storage_shrinks) {
    std::vector<Chart> charts;
    for (int height : {1024, 512, 128, 32}) {
        Chart chart;
        chart.binding = charts.size();
        chart.x0 = chart.y0 = 0;
        chart.x1 = 1024;
        chart.y1 = height;
        charts.push_back(chart);
    }
    auto pages = pack_charts(charts);
    CHECK_EQ(pages.size(), 4u);
    CHECK_EQ(texture_rows(pages), 1696u);
    for (const auto& c : charts) {
        CHECK_EQ(c.page, c.binding);
        CHECK_EQ(c.top, 0);
        CHECK_EQ(c.left, 0);
        CHECK_EQ(pages.at(c.page).height, c.height());
    }
    charts.back().y1 = 384;  // 512 + 384 + 128 fills one page exactly
    pages = pack_charts(charts);
    CHECK_EQ(pages.size(), 2u);
    CHECK_EQ(texture_rows(pages), 2048u);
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

// Cranes_Bake holds black cards for the light builder. The world lists it, and nothing in the game loads it.
TEST(scene_chunk_leaves_out_only_a_level_that_nothing_loads) {
    amr::campaign::ChapterSpec spec;
    spec.sublevels = {"Hall", "Arena", "Yard", "Cellar", "Cards"};
    spec.zones = {{"Start_p", "Hall"}};
    CHECK(may_load(spec, "Cards"));  // nothing is known about its actions
    spec.loads = {{7, {"Hall", "Arena"}}};
    spec.streaming_volumes = {{3, {"Yard"}}};
    spec.live_sets = {{"Start_p", "Cellar"}};
    for (const char* level : {"Hall", "Arena", "Yard", "Cellar"}) CHECK(may_load(spec, level));
    CHECK(!may_load(spec, "Cards"));
}

// The stage of chapter 3 has the packages of its zones, and Cranes_Bake is in none of them.
TEST(scene_chunk_asks_no_package_of_a_level_that_nothing_loads) {
    amr::campaign::ChapterSpec spec;
    spec.sublevels = {"Hall", "Song", "Arena", "Cards"};
    spec.zones = {{"Start_p", "Hall"}};
    spec.loads = {{7, {"Song", "Arena"}}};
    std::string asked, why;
    const auto drawn = [&](const std::string& level) {
        asked += level + " ";
        return std::string(level == "Song" ? "" : "StaticMeshComponent");
    };
    CHECK(left_out(spec, "Cards", drawn));
    CHECK(asked.empty());
    CHECK(!left_out(spec, "Song", drawn));
    try {
        left_out(spec, "Arena", drawn);
    } catch (const std::runtime_error& e) {
        why = e.what();
    }
    CHECK(why == "Arena has a StaticMeshComponent and is in no scene");
    CHECK(asked == "Song Arena ");
}

// Mall_p has the same one draw in a zone with runner materials and in a zone without any.
TEST(scene_chunk_of_a_level_is_the_same_from_every_zone) {
    SceneData src;
    src.vertices.resize(6);
    src.indices = {0, 1, 2, 0, 1, 2};
    src.materials.resize(2);
    src.materials[1].flags = kMaterialRunnerVision;
    src.materials[1].runner_actor = "Pipe";
    src.flags = kSceneZUp | kSceneRunnerActors;
    SceneDraw d;
    d.vertex_count = d.index_count = 3;
    d.material_index = 0;
    Extract plain, runner;
    plain.append(src, d);
    CHECK_EQ(plain.chunk.scene.flags, uint32_t(kSceneZUp));
    d.material_index = 1;
    runner.append(src, d);
    d.material_index = 0;
    runner.append(src, d);  // the bit stays when a plain material follows
    CHECK_EQ(runner.chunk.scene.flags, uint32_t(kSceneZUp | kSceneRunnerActors));
}

TEST(scene_chunk_needs_a_row_only_for_a_level_with_a_picture) {
    const std::map<std::string, uint64_t> members{{"Hall", 5}};
    CHECK_EQ(levels::rows_of(members, "Hall", true), uint64_t(5));
    CHECK_EQ(levels::rows_of(members, "Song", false), uint64_t(0));
    std::string why;
    try {
        levels::rows_of(members, "Roof", true);
    } catch (const std::runtime_error& e) {
        why = e.what();
    }
    CHECK(why.find("Roof") == 0);
}

// Mall_Roof comes with the last action of its chapter, seven levels to one of the zone it is played in.
TEST(scene_chunk_finds_the_live_set_of_a_level_without_a_scene) {
    amr::campaign::ChapterSpec spec;
    spec.sublevels = {"Hall", "City", "Song", "Roof", "Roof_Art", "Sky"};
    spec.zones = {{"Start_p", "Hall"}, {"Start_p", "Sky"}};
    spec.loads = {{7, {"Hall", "City"}}, {8, {"Song"}}, {9, {"Roof", "Roof_Art", "Sky"}}};
    // City is a late level of the first zone. The last set holds nothing that the one before does not.
    spec.live_sets = {{"Start_p", "Hall", "City"}, {"Start_p", "Roof", "Roof_Art", "Sky"}, {"Start_p", "Roof"}};
    spec.live_sets.push_back({"Start_p", "Song"});
    const auto drawn = [](const std::string& level) { return level != "Song"; };
    CHECK((live_sets_with_new_pictures(spec, drawn) == std::vector<size_t>{1}));
    CHECK((live_sets_with_new_pictures(spec, [](const std::string&) { return true; }) == std::vector<size_t>{1, 3}));
}

TEST(scene_chunk_reads_the_list_of_a_live_set) {
    amrtest::TempDir dir("levels-XXXXXX");
    const auto file = dir.path + "/zone.levels";
    std::ofstream(file) << "Start_p\nRoof_Art\nRoof\n";
    CHECK(amr::campaign::holds_levels(file, {"Start_p", "Roof", "Roof_Art"}));
    CHECK(!amr::campaign::holds_levels(file, {"Start_p", "Roof"}));
    CHECK(!amr::campaign::holds_levels(file, {"Start_p", "Roof", "Sky"}));
    CHECK(!amr::campaign::holds_levels(file + ".no", {"Start_p"}));
}
