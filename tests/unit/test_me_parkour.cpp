#include <string>
#include <vector>

#include "core/me_parkour.h"
#include "test.h"

using namespace amr;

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
