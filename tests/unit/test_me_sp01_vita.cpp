#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "core/audio_runtime.h"
#include "core/kismet.h"
#include "core/me_sp01.h"
#include "core/scene_binding.h"
#include "temp_dir.h"
#include "test.h"
#include "vita/me_sp01_vita.h"
#include "vita/scene_file.h"

using namespace amr;
using namespace amr::vita;

namespace {

void activate_sp01_factories(sp01::Session& session) {
    auto& w = session.scene.world;
    auto& k = *w.kismet();
    auto* base = w.linker().find_class("Engine.SeqAct_ActorFactory");
    for (auto* seq : k.sequences())
        for (auto* node : k.sequence_objects(seq))
            if (base && node && node->cls && node->is_a(base))
                k.activate_input(node, 0);
}

bool tick_until_sp01_levels(Sp01VitaSession& session, const sp01::Levels& want) {
    PadSample pad;
    pad.dt = 1.f / 30;
    for (int frame = 0; frame < 1200; ++frame) {
        if (!session.tick_pad(pad)) return false;
        const auto loaded = session.telemetry().active_maps;
        if (loaded.size() == want.size() &&
            std::is_permutation(loaded.begin(), loaded.end(), want.begin(), want.end()))
            return true;
    }
    return false;
}

bool finite_vertex(const AliceDrawVertex& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

}  // namespace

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

TEST(me_sp01_vita_zone_swap_contract_is_closed_without_story) {
    Sp01VitaSession session;
    CHECK(session.active_zone() == Sp01RenderZone::Zone0);
    CHECK(!session.pending_zone_swap());

    Sp01VitaOptions options;
    options.root = "unused";
    options.language = "FRA";
    amrtest::TempDir root("me-sp01-zone-XXXXXX");
    options.stage = root.path + "/sp01_z0";
    std::string why;
    CHECK(!session.boot(options, why));
    CHECK(session.zone_scene_path(Sp01RenderZone::Zone0) == options.stage + "/scene/Edge_p.vsc");
    const size_t slash = options.stage.find_last_of('/');
    const std::string zone2 = options.stage.substr(0, slash + 1) + "sp01_z2";
    CHECK(session.zone_scene_path(Sp01RenderZone::Zone2) == zone2 + "/scene/Edge_Pt2.vsc");
    CHECK(session.zone_audio_dir(Sp01RenderZone::Zone2) == zone2 + "/audio/FRA");

    SceneBindingPlan empty_plan({});
    why.clear();
    CHECK(!session.commit_zone_swap(Sp01RenderZone::Zone2, empty_plan, why));
    CHECK(!why.empty());
    CHECK(session.active_zone() == Sp01RenderZone::Zone0);
    CHECK(!session.telemetry().pending_zone_swap);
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
    const std::string chars = std::string(stage) + "/scene/characters/";
    const bool any_npc_cooked = std::filesystem::exists(chars + "celeste.vsk") ||
                                std::filesystem::exists(chars + "cop-patrol.vsk") ||
                                std::filesystem::exists(chars + "helicopter.vsk");
    CHECK(cast.npc_available() == any_npc_cooked);
    std::vector<AliceDrawVertex> arms(cast.upper.vertices.size()), legs(cast.parts[0].vertices.size()), npc;
    if (cast.npc_available() && !cast.npcs.empty()) npc.resize(cast.npcs[0].vertices.size());
    CHECK(cast.skin(arms.data(), legs.data(), npc.empty() ? nullptr : npc.data()));
}

TEST(me_sp01_vita_factory_npcs_skin_and_pt2_zone_swap) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data && !stage) return;
    CHECK(data && stage);
    if (!data || !stage) return;

    const std::string chars = std::string(stage) + "/scene/characters/";
    CHECK(std::filesystem::exists(chars + "cop-patrol.vsk"));
    CHECK(std::filesystem::exists(chars + "cop-patrol-head4.vsk"));
    CHECK(std::filesystem::exists(chars + "cop-patrol-head5.vsk"));
    CHECK(std::filesystem::exists(chars + "cop-swat.vsk"));
    CHECK(std::filesystem::exists(chars + "helicopter.vsk"));
    CHECK(std::filesystem::exists(chars + "helicopter-hover.van"));

    Sp01VitaSession session;
    Sp01VitaOptions options;
    options.root = data;
    options.stage = stage;
    options.language = "FRA";
    std::string why;
    CHECK(session.boot(options, why));
    if (!why.empty()) return;
    CHECK(session.start(why));
    if (!why.empty()) return;

    activate_sp01_factories(session.story());
    PadSample pad;
    pad.dt = 1.f / 60;
    for (int i = 0; i < 240; ++i) CHECK(session.tick_pad(pad));

    CHECK(session.load_characters(why));
    if (!why.empty()) return;
    CHECK(session.capture_characters(why));
    if (!why.empty()) return;
    auto& cast = session.characters();
    auto* bot_class = session.story().scene.world.linker().find_class("TdGame.TdBotPawn");
    auto* helicopter_class = session.story().scene.world.linker().find_class("TdGame.TdVehicle_Helicopter");
    size_t spawned_bots = 0, spawned_helicopters = 0;
    for (Object* actor : session.story().scene.world.actors()) {
        if (!actor || !session.story().scene.world.is_live(actor)) continue;
        spawned_bots += bot_class && actor->is_a(bot_class) ? 1 : 0;
        spawned_helicopters += helicopter_class && actor->is_a(helicopter_class) ? 1 : 0;
    }
    CHECK_EQ(spawned_bots, 25u);
    CHECK_EQ(spawned_helicopters, 1u);

    bool patrol_mesh = false, swat_mesh = false, heli_mesh = false;
    for (size_t mesh = 0; mesh < cast.npc_mesh_count(); ++mesh) {
        patrol_mesh |= cast.npc_mesh_kind(mesh) == Sp01NpcMeshKind::PatrolCop;
        swat_mesh |= cast.npc_mesh_kind(mesh) == Sp01NpcMeshKind::Swat;
        heli_mesh |= cast.npc_mesh_kind(mesh) == Sp01NpcMeshKind::Helicopter;
    }
    CHECK(patrol_mesh);
    CHECK(swat_mesh);
    CHECK(heli_mesh);

    auto& w = session.story().scene.world;
    auto* pawn = w.local_player() && w.local_player()->controller()
                     ? w.get_object(w.local_player()->controller(), "Pawn") : nullptr;
    CHECK(pawn && w.is_live(pawn));
    Object* near_actor = nullptr;
    size_t bots = 0, helicopters = 0;
    for (size_t row = 0; row < cast.live_npc_count(); ++row) {
        const auto& npc = cast.live_npc(row);
        CHECK(npc.mesh < cast.npc_mesh_count());
        CHECK(std::isfinite(npc.distance_sq));
        for (float v : npc.placement.m) CHECK(std::isfinite(v));
        if (npc.kind == Sp01NpcMeshKind::Helicopter) ++helicopters;
        else if (npc.kind != Sp01NpcMeshKind::Celeste) {
            ++bots;
            if (!near_actor) near_actor = npc.actor;
        }
    }
    CHECK(cast.live_npc_count() >= 2);
    CHECK(bots >= 1);
    CHECK(helicopters == 1);

    // The factories cover the whole chapter, so the nearest spawned cops are
    // correctly beyond the adapter's 150 m draw distance at Edge_Start. Move
    // the pawn beside one bound cop for one capture, then restore the exact
    // story position before driving the Pt1 -> Pt2 transition.
    if (pawn && near_actor) {
        const Vec3 original = w.get_vec(pawn, "Location");
        Vec3 near = w.get_vec(near_actor, "Location");
        near.x += 180.f;
        near.z += 24.f;
        w.set_vec(pawn, "Location", near);
        CHECK(session.capture_characters(why));
        w.set_vec(pawn, "Location", original);
    }
    if (!why.empty()) return;

    size_t visible = 0, live_poses = 0, fallback_poses = 0;
    for (size_t row = 0; row < cast.live_npc_count(); ++row) {
        const auto& npc = cast.live_npc(row);
        visible += npc.visible ? 1 : 0;
        live_poses += npc.live_pose ? 1 : 0;
        fallback_poses += npc.fallback_pose ? 1 : 0;
    }
    std::printf("    npc census rows=%u/%u bots=%u helicopter=%u visible=%u live=%u fallback=%u\n",
                unsigned(cast.live_npc_count()), unsigned(Sp01VitaCharacters::kMaxLiveNpcs),
                unsigned(bots), unsigned(helicopters), unsigned(visible), unsigned(live_poses),
                unsigned(fallback_poses));
    CHECK(visible >= 1);
    CHECK(live_poses >= 1);
    CHECK(fallback_poses >= 1);

    std::vector<AliceDrawVertex> arms(cast.upper.vertices.size()), legs(cast.parts[0].vertices.size());
    std::vector<std::vector<AliceDrawVertex>> npc_storage(cast.live_npc_count());
    std::vector<AliceDrawVertex*> npc_out(cast.live_npc_count(), nullptr);
    for (size_t row = 0; row < cast.live_npc_count(); ++row) {
        const auto mesh = cast.live_npc(row).mesh;
        npc_storage[row].resize(cast.npcs[mesh].vertices.size());
        npc_out[row] = npc_storage[row].data();
    }
    CHECK(cast.skin_multi(arms.data(), legs.data(), npc_out.data(), npc_out.size()));
    bool nonzero_npc_vertex = false;
    for (size_t row = 0; row < cast.live_npc_count(); ++row) {
        if (!cast.live_npc(row).visible) continue;
        for (const auto& vertex : npc_storage[row]) {
            CHECK(finite_vertex(vertex));
            nonzero_npc_vertex |= vertex.x != 0.f || vertex.y != 0.f || vertex.z != 0.f;
        }
    }
    CHECK(nonzero_npc_vertex);

    auto* hud_before = session.hud();
    CHECK(pawn && w.is_live(pawn));
    CHECK(hud_before != nullptr);

    auto* intro = sp01::checkpoint(w, "After_Intro");
    CHECK(intro != nullptr);
    if (!intro) return;
    const auto z1 = sp01::restore_levels(w, intro);
    CHECK(w.kismet()->send_remote(names().make("IntroCS_Finished"), pawn));
    CHECK(tick_until_sp01_levels(session, z1));

    auto* wi = w.world_info();
    Object* trigger = nullptr;
    for (auto* obj : w.actors())
        if (obj && wi && obj->package == wi->package && obj->export_index + 1 == 2000) trigger = obj;
    CHECK(trigger != nullptr);
    if (!trigger) return;
    w.kismet()->notify_touch(trigger, pawn, true);
    auto* prologue = sp01::checkpoint(w, "News_Chopper");
    CHECK(prologue != nullptr);
    if (!prologue) return;
    const auto z2 = sp01::restore_levels(w, prologue);
    CHECK(tick_until_sp01_levels(session, z2));
    CHECK(session.pending_zone_swap());

    SceneData pt2_scene;
    CHECK(load_scene_file(session.zone_scene_path(Sp01RenderZone::Zone2), &pt2_scene, &why));
    CHECK_EQ(pt2_scene.bindings.size(), 80u);
    SceneBindingPlan pt2_plan(pt2_scene.bindings);
    CHECK(session.commit_zone_swap(Sp01RenderZone::Zone2, pt2_plan, why));
    if (!why.empty()) return;
    CHECK(session.active_zone() == Sp01RenderZone::Zone2);
    CHECK(!session.pending_zone_swap());
    CHECK_EQ(session.telemetry().zone_mover_bindings, 80u);
    CHECK_EQ(session.telemetry().zone_resolved_movers, 80u);

    auto* audio = audio_instance(*session.runtime().vm);
    CHECK(audio != nullptr);
    if (audio) {
        CHECK(audio->ready());
        audio->flush_output();
        CHECK(audio->error().empty());
        CHECK_EQ(audio->stats().errors, 0);
    }
    CHECK(pawn && w.is_live(pawn));
    CHECK(session.hud() == hud_before);
    CHECK(session.story().streaming != nullptr);

    CHECK(session.capture_characters(why));
    CHECK(cast.live_npc_count() >= 2);
    std::printf("    zone swap Pt1->Pt2 movers=%u/%u audio_errors=%u npc_rows=%u\n",
                unsigned(session.telemetry().zone_resolved_movers),
                unsigned(session.telemetry().zone_mover_bindings),
                audio ? unsigned(audio->stats().errors) : 0u,
                unsigned(cast.live_npc_count()));
}
