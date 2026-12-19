#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "core/kismet.h"
#include "core/me_parkour.h"
#include "core/me_sp01.h"
#include "core/ue_math.h"
#include "test.h"

using namespace amr;

TEST(me_parkour_projects_in_3d_and_returns_segment_units) {
    const Vec3 samples[]{{0,0,0}, {0,0,0}, {0,0,8}, {6,0,8}};
    Vec3 p{2,0,3};
    CHECK(me_closest_spline_point(samples, 4, p, p) == 1.375f);
    CHECK(p.x == 0 && p.z == 3);
    CHECK(me_closest_spline_point(samples, 4, {3,1,8}, p) == 2.5f);
    CHECK(p.x == 3 && p.y == 0 && p.z == 8);
    CHECK(me_closest_spline_point(samples, 4, {12,0,8}, p) == 3);
    CHECK(p.x == 6 && p.z == 8);
    CHECK(me_closest_spline_point(samples, 4, {0,0,1}, p, 2) == 2);
    CHECK(p.z == 8);
    CHECK(me_closest_spline_point(nullptr, 0, {}, p) < 0);
}

TEST(me_parkour_vault_respects_script_speed_and_lands_on_target) {
    const auto first = me_vault_velocity({-60, 0, 80}, 250, 0, -800, .1f, false);
    CHECK(first.x == -150 && first.y == 0 && first.z == 200);
    const auto last = me_vault_velocity({0, 3, 4}, 250, 0, -800, .1f, false);
    CHECK(last.x == 0 && last.y == 30 && last.z == 40);
    const auto down = me_vault_velocity({60, 80, -20}, 500, 0, -800, .1f, true);
    CHECK(down.x == 300 && down.y == 400 && down.z < 0 && down.z > -200);
    const auto paused = me_vault_velocity({1, 0, 1}, 250, 0, -800, 0, true);
    CHECK(paused.x == 0 && paused.z == 0);
}

TEST(me_parkour_routes_edges_not_repeats_and_pauses_on_release) {
    MeParkourInput input;
    std::vector<std::string> events;
    auto send = [&](const char* action) { events.emplace_back(action); };
    input.update(MeL1, send);
    input.update(MeL1, send);
    input.update(MeL2, send);
    input.update(MeStart, send);
    CHECK(events == std::vector<std::string>({"Jump", "StopJump", "Crouch", "StopCrouch"}));
    input.update(0, send);
    CHECK(events.size() == 5 && events.back() == "PauseGame");
}

TEST(me_parkour_combat_edges_use_exported_commands) {
    MeParkourInput input;
    std::vector<std::string> events;
    auto send = [&](const char* action) { events.emplace_back(action); };
    input.update(MeSquare, send);
    input.update(MeTriangle, send);
    input.update(MeTriangle, send);
    input.update(0, send);
    input.update(MeTriangle, send);
    input.update(0, send);
    CHECK(events == std::vector<std::string>({"AttackPress", "AttackRelease",
                                              "PressedSwitchWeapon", "PressedSwitchWeapon"}));
}

TEST(me_parkour_story_combat_inputs) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data && !stage) return;
    CHECK(data && stage);
    if (!data || !stage) return;
    const std::string root(stage);
    const auto levels = sp01::read_levels(root + "/zone0.levels");
    MeRuntime runtime;
    sp01::boot(runtime, data, root + "/plain", levels, "FRA");
    sp01::Session session(runtime);
    session.prepare(levels, root);
    const auto game = session.start();
    CHECK(game.error.empty() && game.pawn && game.player_controller);
    if (!game.error.empty() || !game.pawn || !game.player_controller) return;
    auto& w = session.scene.world;
    PadSample pad{};
    pad.dt = 1.f / 60;
    auto& k = *w.kismet();
    auto* factory = w.linker().find_class("TdGame.SeqAct_TdActorFactory");
    CHECK(factory);
    if (!factory) return;
    for (auto* seq : k.sequences())
        for (auto* node : k.sequence_objects(seq))
            if (node && node->is_a(factory)) CHECK(k.activate_input(node, 0));
    for (int i = 0; i < 120; ++i) CHECK(session.tick(pad));
    Object* bot = nullptr;
    for (const auto& pair : k.spawned())
        if (pair.pawn && pair.controller && w.is_live(pair.pawn)) {
            bot = pair.pawn;
            break;
        }
    CHECK(bot);
    if (!bot) return;
    auto* hp = w.prop_of(bot, "Health");
    CHECK(hp && hp->pk == PropKind::Int);
    if (!hp || hp->pk != PropKind::Int) return;
    auto health = [&] {
        int32_t value;
        std::memcpy(&value, bot->props + hp->offset, sizeof value);
        return value;
    };
    for (const auto button : {MeSquare, MeTriangle}) {
        // Put the armed bot in range, facing away for the rear disarm.
        // Supply the render timestamp missing from a headless run.
        const auto before = health();
        const auto p = w.get_vec(game.pawn, "Location");
        const auto yaw = w.get_rot(game.player_controller, "Rotation").yaw;
        const auto& math = UeMath::get();
        w.set_vec(bot, "Location", {p.x + 115 * math.cos_u(yaw), p.y + 115 * math.sin_u(yaw), p.z});
        if (button == MeTriangle) w.set_rot(bot, "Rotation", w.get_rot(game.pawn, "Rotation"));
        w.set_float(bot, "LastRenderTime", w.time());
        CHECK(w.event(game.player_controller, "MaintainEnemyList"));
        const int expected = button == MeSquare ? 17 : 18;
        bool seen = false, targeted = false, disarmed = false;
        for (int i = 0; i < 180; ++i) {
            pad.buttons = i < 5 ? button : 0;
            CHECK(session.tick(pad));
            const auto move = w.get_byte(game.pawn, "MovementState");
            seen |= move == expected;
            targeted |= w.get_object(game.player_controller, "TargetPawn") == bot;
            disarmed |= w.get_byte(bot, "MovementState") == 36;
            if (!w.event_errors().empty() || !w.vm().missing_natives().empty()) break;
        }
        for (const auto& error : w.event_errors()) std::printf("event %s\n", error.first.c_str());
        for (const auto& name : w.vm().missing_natives()) std::printf("missing %s\n", name.c_str());
        std::printf("SP01 move=%d seen=%d health=%d->%d targeted=%d disarmed=%d weapon=%d\n",
                    expected, seen, before, health(), targeted, disarmed, !!w.get_object(game.pawn, "Weapon"));
        CHECK(seen);
        if (button == MeSquare) {
            CHECK(health() > 0 && health() < before);
        } else {
            CHECK(targeted && disarmed && w.get_object(game.pawn, "Weapon"));
        }
        CHECK(w.get_byte(game.pawn, "MovementState") == 1);
        CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
    }
    // This gate covers combat and clip retention. Surface mesh decoder
    // diagnostics separately (the v536 SCAR mesh has a different prefix).
    for (const auto& error : take_native_export_errors()) {
        std::printf("SP01 asset diagnostic: %s\n", error.c_str());
        CHECK(error.find("AnimSequence") == std::string::npos);
        CHECK(error.find("not retained") == std::string::npos);
    }
}

TEST(me_parkour_preserves_held_action_across_a_chord) {
    MeParkourInput input;
    std::vector<std::string> events;
    auto send = [&](const char* action) { events.emplace_back(action); };
    input.update(MeL1 | MeR1, send);
    input.update(MeL1 | MeR2, send);
    input.update(MeCross, send);
    input.update(MeCircle, send);
    input.update(0, send);
    CHECK(events == std::vector<std::string>({"Jump", "LookBehind", "AttemptReactionTime", "StopJump",
                                               "UsePress", "UseRelease", "LookAtPress", "LookAtRelease"}));
}
