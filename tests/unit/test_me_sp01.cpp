#include <cstdlib>
#include <sstream>
#include <stdexcept>
#include <string>

#include "core/me_sp01.h"
#include "test.h"

using namespace amr;

TEST(me_sp01_manifest_preserves_order_and_music_suffix) {
    std::istringstream rows("Edge_p\r\nEdge_Pt1-Pt2_Slc\r\nEdge_Pt2_Spt\r\nEdge_SB01_Mus_\r\n");
    const auto levels = sp01::parse_levels(rows);
    CHECK(levels == sp01::Levels({"Edge_p", "Edge_Pt1-Pt2_Slc", "Edge_Pt2_Spt", "Edge_SB01_Mus_"}));
    const auto order = sp01::packages(levels);
    CHECK(order.size() == 12 && order[5] == "TdGame" && order[6] == "TdSharedContent" &&
          order[7] == "TdSpContent" && order[8] == "Edge_p" &&
          order.back() == "Edge_SB01_Mus_");
}

TEST(me_sp01_manifest_rejects_wrong_root_path_and_case_folded_duplicates) {
    for (const char* input : {"", "Edge_Bac Edge_p", "Tutorial_p", "Edge_p Edge_Bac Edge_bac",
                              "Edge_p Edge_../x", "Edge_p Edge_a\\b", "Edge_p Edge_p.upk"}) {
        std::istringstream rows(input);
        bool failed = false;
        try { sp01::parse_levels(rows); }
        catch (const std::runtime_error&) { failed = true; }
        CHECK(failed);
    }
}

TEST(me_sp01_edge_start_matches_the_adopted_checkpoint_and_story_login) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data && !stage) return;
    CHECK(data && stage);
    if (!data || !stage) return;
    const std::string root(stage);
    const auto levels = sp01::read_levels(root + "/zone0.levels");
    MeRuntime rt;
    sp01::boot(rt, data, root + "/plain", levels, "FRA");
    sp01::Session session(rt);
    session.prepare(levels, root);
    auto& w = session.scene.world;
    CHECK(w.actors().size() == 4462);
    auto* start = sp01::checkpoint(w, "Edge_Start");
    CHECK(start && start->export_index == 1801);
    CHECK(sp01::checkpoint(w, "EDGE_START") == start);
    CHECK(!sp01::checkpoint(w, ""));
    CHECK(!sp01::checkpoint(w, "Edge_Missing"));
    const auto game = session.start();
    CHECK(game.pawn && game.player_start == start);
    if (!game.pawn) return;
    const auto spawn = w.get_vec(game.pawn, "Location");
    CHECK_NEAR(spawn.x, 32206.53, .01);
    CHECK_NEAR(spawn.y, -4798.87, .01);
    CHECK_NEAR(spawn.z, 15277.21, .01);
    CHECK(session.streaming->stats().initial == 18 && session.streaming->stats().levels == 23);
    CHECK(session.scene.collision.size() == 19 && session.scene.volumes.size() == 2);
    CHECK(session.scene.volumes.level("Edge_Pt1-Pt2_Slc") && !session.scene.volumes.level("Edge_p"));
    PadSample pad;
    pad.dt = 1.f / 60;
    for (int i = 0; i < 60; ++i) CHECK(session.tick(pad));
    CHECK(w.local_player()->ticks() == 60);
    PlayerCameraPOV view;
    std::string why;
    CHECK(session.player_view(view, why) && view.fov > 0);
    CHECK(w.event_errors().empty());
    CHECK(rt.vm->missing_natives().empty());
}
