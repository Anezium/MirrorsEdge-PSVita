#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "core/scene_binding.h"
#include "temp_dir.h"
#include "test.h"
#include "vita/me_sp01_vita.h"
#include "vita/scene_file.h"

using namespace amr;
using namespace amr::vita;

TEST(me_sp01_vita_live_flag_is_opt_in) {
    amrtest::TempDir root("me-sp01-flag-XXXXXX");
    CHECK(!sp01_live_flag_present(root.path));
    std::filesystem::create_directories(root.path + "/sp01_z0");
    CHECK(!sp01_live_flag_present(root.path));
    std::ofstream(root.path + "/sp01_z0/live.flag") << "live\n";
    CHECK(sp01_live_flag_present(root.path));
}

TEST(me_sp01_vita_rejects_invalid_boot_options_before_loading) {
    Sp01VitaSession session;
    std::string why;
    Sp01VitaOptions options;
    CHECK(!session.boot(options, why) && !why.empty());
    options.root = "unused";
    options.language = "DEU";
    why.clear();
    CHECK(!session.boot(options, why) && !why.empty());
    CHECK(!session.started());
}

TEST(me_sp01_vita_adapter_boots_edge_start_on_host) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data && !stage) return;
    CHECK(data && stage);
    if (!data || !stage) return;

    Sp01VitaSession session;
    Sp01VitaOptions options;
    options.root = data;
    options.stage = stage;
    options.language = "FRA";
    std::string why;
    CHECK(session.boot(options, why));
    if (!why.empty()) return;
    CHECK(session.hud() != nullptr);
    CHECK(session.post().high >= session.post().low);

    std::vector<std::string> checkpoints;
    session.set_checkpoint_observer([&](const std::string& name) { checkpoints.push_back(name); });
    CHECK(session.start(why));
    if (!why.empty()) return;
    CHECK(checkpoints == std::vector<std::string>{"Edge_Start"});

    SceneData scene;
    CHECK(load_scene_file(std::string(stage) + "/scene/Edge_p.vsc", &scene, &why));
    SceneBindingPlan plan(scene.bindings);
    const auto& states = session.sync_bindings(plan);
    CHECK_EQ(states.size(), 101u);
    CHECK(session.bindings_complete());
    CHECK_EQ(session.telemetry().resolved_movers, states.size());

    PadSample pad;
    pad.dt = 1.f / 60;
    CHECK(session.tick_pad(pad));
    // The persistent Edge_p package plus the 18 streamed sublevels are
    // already resident at Edge_Start; one input frame is enough to exercise
    // the live player path before reading telemetry.
    PlayerCameraPOV view;
    CHECK(session.player_view(view, why));
    CHECK(session.near_clip() > 0);
    const auto memory = session.telemetry();
    CHECK_EQ(memory.active_maps.size(), 19u);
    CHECK(memory.visible_maps.size() == 19u);
    CHECK(memory.linker_graph_bytes > 0);
    CHECK(memory.collision_bytes > 0);
    CHECK(memory.checkpoint == "Edge_Start");
    CHECK_EQ(memory.pt1_resident, 9u);
    CHECK_EQ(memory.pt2_arrivals_resident, 0u);
    CHECK(memory.pending_loads.empty());
    CHECK(memory.pending_unloads.empty());

    CHECK(session.load_characters(why));
    if (!why.empty()) return;
    CHECK(session.capture_characters(why));
    if (!why.empty()) return;
    auto& cast = session.characters();
    CHECK_EQ(cast.upper.vertices.size(), 4037u);
    CHECK_EQ(cast.parts.size(), 1u);
    CHECK_EQ(cast.parts[0].vertices.size(), 3120u);
    const bool celeste_cooked = std::filesystem::exists(std::string(stage) + "/scene/characters/celeste.vsk");
    CHECK(cast.npc_available() == celeste_cooked);
    std::vector<AliceDrawVertex> arms(cast.upper.vertices.size()), legs(cast.parts[0].vertices.size()), npc;
    if (cast.npc_available()) npc.resize(cast.npcs[0].vertices.size());
    CHECK(cast.skin(arms.data(), legs.data(), npc.empty() ? nullptr : npc.data()));
}
