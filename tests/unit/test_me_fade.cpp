// The fades of the PC HUD, tick by tick. Every expected value comes from the script defaults, the
// Kismet nodes and the curve of the native 0x01267330, not from the code under test.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/kismet.h"
#include "core/me_fade.h"
#include "core/me_hud.h"
#include "core/me_sp01.h"
#include "core/me_world.h"
#include "core/player.h"
#include "test.h"
#include "vita/me_sp01_vita.h"

using namespace amr;
using namespace amr::vita;

namespace {

constexpr float kStep = 1.f / 30;

// The opacity of a fade of `seconds`, `ticks` ticks after its start.
float pc_fade_in(int ticks, float seconds, float step = kStep) {
    float t = 0;
    for (int i = 0; i < ticks; ++i) t = std::min(1.f, t + std::min(.066f, step) / seconds);
    return 1 - t * t * (3 - 2 * t);
}
float pc_fade_out(int ticks, float seconds, float step = kStep) { return 1 - pc_fade_in(ticks, seconds, step); }

// FadeInEffect of Startup_INT, node by node.
void pc_material(const float scene[3], const float color[3], float fade_in_amount, float out[3]) {
    const float a = 1 - fade_in_amount, p = std::pow(a, 1.5f);
    float dot = 0;
    for (int i = 0; i < 3; ++i) dot += (color[i] - scene[i]) * (color[i] - scene[i]);
    const float m = std::clamp((1 - std::clamp(.577f * dot, 0.f, 1.f)) * 2.5f * a, 0.f, 1.f);
    for (int i = 0; i < 3; ++i) {
        const float keyed = scene[i] + m * (color[i] - scene[i]);
        const float plain = scene[i] + p * (color[i] - scene[i]);
        out[i] = keyed + p * (plain - keyed);
    }
}

struct Story {
    Sp01VitaSession session;

    Story(const char* chapter, const char* data, const char* stage) {
        Sp01VitaOptions opt;
        if (chapter) opt.chapter = chapter;
        opt.language = "FRA";
        opt.root = data;
        opt.stage = stage;
        std::string why;
        if (!session.boot(opt, why) || !session.start(why)) throw std::runtime_error(why);
    }
    World& w() { return session.story().scene.world; }
    Object* pc() { return w().local_player()->controller(); }
    Object* pawn() { return w().get_object(pc(), "Pawn"); }
    Object* hud() { return w().get_object(pc(), "myHUD"); }
    bool dead() {
        const auto* frame = w().script_state(pc());
        return frame && frame->state && frame->state->name == names().make("Dead");
    }
    void at(const std::string& point) {
        std::string why;
        if (!session.advance_to_playable_start(why) || !session.resume_checkpoint(point, why))
            throw std::runtime_error(point + ": " + why);
    }
    MeScreenFade tick() {
        PadSample pad{};
        pad.dt = kStep;
        if (!session.tick_pad(pad)) throw std::runtime_error("the game stopped");
        for (const auto& name : w().vm().missing_natives()) throw std::runtime_error("missing " + name);
        for (const auto& error : w().event_errors()) throw std::runtime_error(error.first);
        return session.story().hud_telemetry().fade;
    }
};

void check_fade(const MeScreenFade& fade, float amount, float color) {
    CHECK_NEAR(fade.amount, amount, 2e-3f);
    if (amount > 0) for (float c : fade.color) CHECK_EQ(c, color);
}

// From white to the whole picture, after a tick that ended all white.
void check_respawn(Story& story, float seconds = 1.f) {
    const int ticks = int(std::ceil(seconds / kStep));
    for (int i = 1; i <= ticks + 5; ++i) check_fade(story.tick(), pc_fade_in(i, seconds), 1);
}

const char* flight_stage() { return std::getenv("ME_FLIGHT_STAGE"); }
const char* story_data() { return std::getenv("ME_SP01_DATA"); }

}  // namespace

TEST(me_fade_material_is_the_one_of_the_pc) {
    const float white[3]{1, 1, 1}, black[3]{}, red[3]{.8f, .1f, .05f};
    for (const float* color : {white, black, red})
        for (int step = 0; step <= 20; ++step)
            for (int grey = 0; grey < 27; ++grey) {
                const float scene[3]{float(grey % 3) * .5f, float(grey / 3 % 3) * .5f, float(grey / 9) * .5f};
                float expected[3], actual[3]{scene[0], scene[1], scene[2]};
                pc_material(scene, color, 1 - step / 20.f, expected);
                MeScreenFade fade{step / 20.f, {color[0], color[1], color[2]}};
                fade.apply(actual);
                for (int i = 0; i < 3; ++i) {
                    CHECK_NEAR(actual[i], expected[i], 1e-5f);
                    if (!step) CHECK_EQ(actual[i], scene[i]);
                    if (step == 20) CHECK_NEAR(actual[i], color[i], 1e-6f);
                }
            }
}

// The dying pose has no fade. Then 0.1 s of PlayerRespawnTime, white for the reload, 1.0 s from white.
TEST(me_fade_death_opens_from_white) {
    const char *data = story_data(), *stage = flight_stage();
    if (!data || !stage) { amrtest::skip("needs ME_SP01_DATA and ME_FLIGHT_STAGE"); return; }
    Story story("SP01b", data, stage);
    story.at("After_Office");
    for (int i = 0; i < 60; ++i) story.tick();
    CHECK_EQ(story.tick().amount, 0.f);
    auto* victim = story.pawn();
    CHECK(story.w().event(victim, "Suicide"));
    int dying = 0, dead = 0;
    float overlay = 0;
    MeScreenFade fade = story.tick();
    for (; !fade.movie && dying + dead < 400; fade = story.tick()) {
        CHECK_EQ(fade.amount, 0.f);
        ++(story.dead() ? dead : dying);
        overlay = std::max(overlay, story.session.hud()->state().death_fade);
    }
    std::printf("    %d ticks dying, %d dead, then white\n", dying, dead);
    CHECK_NEAR(dead * kStep, .1f, 2 * kStep);
    CHECK_EQ(overlay, 1.f);
    check_fade(fade, 1, 1);
    CHECK(!story.pawn());
    check_respawn(story);
    CHECK(story.pawn() && story.pawn() != victim);
    CHECK_EQ(story.session.hud()->state().death_fade, 0.f);
}

// TdSPGame.RestartFromLastCheckpoint: 0.5 s to white, then a death.
TEST(me_fade_menu_restart_goes_through_white) {
    const char *data = story_data(), *stage = flight_stage();
    if (!data || !stage) { amrtest::skip("needs ME_SP01_DATA and ME_FLIGHT_STAGE"); return; }
    Story story("SP01b", data, stage);
    story.at("After_Office");
    for (int i = 0; i < 60; ++i) story.tick();
    auto* before = story.pawn();
    CHECK(story.session.press_hud(MeHudKey::Start) == MeHudAction::Pause);
    story.session.press_hud(MeHudKey::Down);
    CHECK(story.session.press_hud(MeHudKey::Cross) == MeHudAction::LastCheckpoint);
    CHECK(story.session.hud()->state().menu == MeHudMenu::None);
    CHECK_EQ(story.session.story().hud_telemetry().fade.amount, 0.f);
    int out = 0;
    MeScreenFade fade = story.tick();
    for (; !fade.movie && out < 60; ++out) {
        check_fade(fade, pc_fade_out(out + 1, .5f), 1);
        if (out < 15) CHECK(story.pawn() == before);
        fade = story.tick();
    }
    std::printf("    reload %d ticks after the menu\n", out + 1);
    CHECK_NEAR((out + 1) * kStep, .5f + .1f, 3 * kStep);
    check_fade(fade, 1, 1);
    CHECK(story.session.press_hud(MeHudKey::Start) == MeHudAction::None);  // no key during the reload
    check_respawn(story);
    CHECK(story.pawn() && story.pawn() != before);
}

// A saved checkpoint starts through LoadMap on the PC: a new HUD, whose first fade has no colour.
TEST(me_fade_saved_checkpoint_opens_from_black) {
    const char *data = story_data(), *stage = flight_stage();
    if (!data || !stage) { amrtest::skip("needs ME_SP01_DATA and ME_FLIGHT_STAGE"); return; }
    Story story("SP01b", data, stage);
    story.at("After_Office");
    for (int i = 1; i <= 35; ++i) check_fade(story.tick(), pc_fade_in(i, 1), 0);
}

// The level script opens both chapters itself, in its first tick: 4.0 s from white.
static void check_chapter_start(const char* chapter, const char* stage) {
    const char* data = story_data();
    if (!data || !stage) { amrtest::skip("needs ME_SP01_DATA, ME_SP01_STAGE and ME_FLIGHT_STAGE"); return; }
    Story story(chapter, data, stage);
    for (int i = 1; i <= 130; ++i) check_fade(story.tick(), pc_fade_in(i, 4), 1);
}
TEST(me_fade_flight_opens_from_white_in_four_seconds) { check_chapter_start("SP01b", flight_stage()); }
TEST(me_fade_prologue_opens_from_white_in_four_seconds) { check_chapter_start(nullptr, std::getenv("ME_SP01_STAGE")); }

// #1483 and #1484 of the Office: 0.2 s to white and 0.2 s back, with the level still on its way.
TEST(me_fade_office_skip_cuts_through_white) {
    const char *data = story_data(), *stage = flight_stage();
    if (!data || !stage) { amrtest::skip("needs ME_SP01_DATA and ME_FLIGHT_STAGE"); return; }
    Story story("SP01b", data, stage);
    story.at("Office");
    for (int i = 0; i < 240; ++i) story.tick();
    auto& w = story.w();
    auto* pawn = story.pawn();
    // Into the trigger in front of the lift.
    w.set_vec(pawn, "Location", {6010, 5700, 12381});
    w.set_rot(pawn, "Rotation", {0, 32768, 0});
    w.set_rot(story.pc(), "Rotation", {0, 32768, 0});
    PadSample walk{};
    walk.dt = kStep;
    walk.ly = 0;
    int wait = 0;
    for (; wait < 600 && !w.get_bool(pawn, "bCutsceneIsSkippable"); ++wait)
        if (!story.session.tick_pad(walk)) throw std::runtime_error("the game stopped");
    CHECK(w.get_bool(pawn, "bCutsceneIsSkippable"));
    CHECK_EQ(story.tick().amount, 0.f);
    story.session.press_hud(MeHudKey::Select);
    std::vector<MeScreenFade> seen;
    for (int i = 0; i < 90; ++i) seen.push_back(story.tick());
    const auto first = std::find_if(seen.begin(), seen.end(), [](const auto& f) { return f.amount > 0; });
    const auto full = std::find_if(first, seen.end(), [](const auto& f) { return f.amount == 1; });
    const auto back = std::find_if(full, seen.end(), [](const auto& f) { return f.amount < 1; });
    CHECK(first != seen.end() && full != seen.end() && back != seen.end());
    std::printf("    white from tick %d, full for %d\n", int(first - seen.begin()) + 1, int(back - full));
    for (auto it = first; it != full; ++it) check_fade(*it, pc_fade_out(int(it - first) + 1, .2f), 1);
    CHECK_EQ(int(full - first), 5);
    CHECK(back - full <= 3);
    for (auto it = back; it != seen.end(); ++it) check_fade(*it, pc_fade_in(int(it - back) + 1, .2f), 1);
    CHECK_EQ(seen.back().amount, 0.f);
}
