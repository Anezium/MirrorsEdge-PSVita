#include <string>
#include <vector>

#include "core/me_parkour.h"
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
