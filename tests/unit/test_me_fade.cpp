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

// FadeInEffect is above the effects of the player and below the HUD. The white of a reload is above both.
TEST(me_fade_is_under_the_hud_and_over_the_effects_of_the_player) {
    ConfigDb db;
    std::string why;
    CHECK(merge_pc_config("TdGameUI.int", "[TdTutorialMessages]\nStep=<StringAliasBindings:GBA_Jump>\n", &db, &why));
    MeHud hud(db, MeHudLanguage::INT);
    CHECK(hud.prompt("Step"));
    std::vector<MeHudRect> plain, hit, faded, covered;
    hud.draw(plain);
    hud.set_hit_flash(1.f);
    hud.draw(hit);
    CHECK(hit.size() > plain.size());
    const auto effects = hit.size() - plain.size();
    hud.set_screen_fade({.5f, {1, 1, 1}});
    hud.draw(faded);
    CHECK_EQ(faded.size(), hit.size());
    for (size_t i = 0; i < std::min(faded.size(), hit.size()); ++i) {
        CHECK_EQ(faded[i].rgba >> 8, hit[i].rgba >> 8);
        CHECK_NEAR(float(faded[i].rgba & 255), float(hit[i].rgba & 255) * (i < effects ? .5f : 1.f), 1.f);
    }
    hud.set_screen_fade({1.f, {1, 1, 1}, true});
    hud.draw(covered);
    CHECK(covered.empty());
    hud.set_hit_flash(0.f);
    hud.set_screen_fade({});
    hud.draw(covered);
    CHECK_EQ(covered.size(), plain.size());
}

// DeathAmount: 0.25, then 0.25 more per second (0x01262080). Then 0.1 s of PlayerRespawnTime, white for the
// reload, 1.0 s from white.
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
    MeScreenFade fade = story.tick();
    const float first = fade.death;
    CHECK_NEAR(first, .25f, .25f * kStep + 1e-4f);
    for (; !fade.movie && dying + dead < 400; fade = story.tick()) {
        CHECK_EQ(fade.amount, 0.f);
        CHECK_NEAR(fade.death, std::min(1.f, first + .25f * kStep * float(dying + dead)), 1e-3f);
        CHECK(story.session.hud()->state().dying);
        CHECK_EQ(story.session.hud()->state().death_fade, 0.f);
        ++(story.dead() ? dead : dying);
    }
    std::printf("    %d ticks dying, %d dead, then white\n", dying, dead);
    CHECK_NEAR(dead * kStep, .1f, 2 * kStep);
    CHECK(dying * kStep > 2.5f);
    check_fade(fade, 1, 1);
    CHECK(!story.pawn());
    check_respawn(story);
    CHECK(story.pawn() && story.pawn() != victim);
    CHECK(!story.session.hud()->state().dying);
    CHECK_EQ(story.tick().death, 0.f);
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
        CHECK(fade.death == 0.f || fade.amount == 1.f);  // the last pass draws one or the other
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
    int checkpoint = -1, control = -1;
    for (int i = 0; i < 90; ++i) {
        seen.push_back(story.tick());
        if (checkpoint < 0 && story.session.story().active_checkpoint() == "Office_AfterCS") checkpoint = i;
        if (control < 0 && !w.get_bool(story.pc(), "bCinematicMode")) control = i;
    }
    // A recorded play of the PC: 1.619 s of game time from the checkpoint to OnTdEnablePlayerInput.
    CHECK(checkpoint >= 0 && control >= 0);
    CHECK_NEAR((control - checkpoint) * kStep, 1.619f, 2 * kStep);
    const auto first = std::find_if(seen.begin(), seen.end(), [](const auto& f) { return f.amount > 0; });
    const auto full = std::find_if(first, seen.end(), [](const auto& f) { return f.amount == 1; });
    const auto back = std::find_if(full, seen.end(), [](const auto& f) { return f.amount < 1; });
    CHECK(first != seen.end() && full != seen.end() && back != seen.end());
    std::printf("    white from tick %d, full for %d\n", int(first - seen.begin()) + 1, int(back - full));
    for (auto it = first; it != full; ++it) check_fade(*it, pc_fade_out(int(it - first) + 1, .2f), 1);
    CHECK_EQ(int(full - first), 5);
    CHECK(back - full <= 2);  // the last step can leave a rounding, and take one tick more
    // The same play: OnTdFadeEffect 1.119 s after the checkpoint, so 0.500 s before the input. The script asks for a
    // level to leave, then waits 1 s. The PC needs 0.1 s to let the level go, here it is gone in the next tick.
    CHECK_NEAR((control - (first - seen.begin())) * kStep, 1.619f - 1.119f, 1.1f * kStep);
    CHECK((first - seen.begin() - checkpoint) * kStep > 1.f && (first - seen.begin() - checkpoint) * kStep < 1.119f + kStep);
    for (auto it = back; it != seen.end(); ++it) check_fade(*it, pc_fade_in(int(it - back) + 1, .2f), 1);
    CHECK_EQ(seen.back().amount, 0.f);
}

// Every pair of time, direction and colour that a SeqAct_TdFadeEffect of the nine chapters has.
TEST(me_fade_nodes_of_the_story_follow_the_curve) {
    const char *data = story_data(), *stage = flight_stage();
    if (!data || !stage) { amrtest::skip("needs ME_SP01_DATA and ME_FLIGHT_STAGE"); return; }
    Story story("SP01b", data, stage);
    story.at("After_Office");
    for (int i = 0; i < 60; ++i) story.tick();
    auto& w = story.w();
    w.set_bool(story.pc(), "bGodMode", true);  // the policemen of the place shoot for the whole test
    auto& k = *w.kismet();
    auto* type = w.linker().find_class("TdGame.SeqAct_TdFadeEffect");
    std::vector<Object*> nodes;
    for (auto* sequence : k.sequences())
        for (auto* node : k.find_seq_objects_by_class(sequence, type, false))
            if (k.linked_ops(node, type, false).empty()) nodes.push_back(node);
    CHECK(nodes.size() >= 2);
    if (nodes.size() < 2) return;
    const auto fire = [&](Object* node, bool out, float seconds, bool white) {
        w.set_float(node, "FadeTime", seconds);
        w.set_byte(node, "FadeEffect", out ? 1 : 0);
        std::memset(node->props + w.prop_of(node, "FadeColor")->offset, white ? 255 : 0, 4);
        CHECK(k.activate_input(node, 0));
    };
    const auto run = [&](bool out, float seconds, bool white, int limit) {
        fire(nodes[0], out, seconds, white);
        const int steps = seconds > 0 ? int(std::ceil(seconds / kStep - 1e-3f)) : 1;
        int ticks = 0;
        do {
            ++ticks;
            const float amount = seconds > 0 ? out ? pc_fade_out(ticks, seconds) : pc_fade_in(ticks, seconds) : out ? 1.f : 0.f;
            check_fade(story.tick(), amount, white);
        } while (w.get_bool(nodes[0], "bActive") && ticks < std::min(steps + 5, limit));
        // Completed one tick after the last step, which can leave a rounding and take one more.
        if (steps <= limit) CHECK(ticks == steps + 1 || ticks == steps + 2);
    };
    for (float seconds : {5.f, 4.f, 3.5f, 3.f, 2.f, 1.5f, 1.f, .2f, .04f, 0.f}) {
        run(true, seconds, true, 1000);
        run(false, seconds == 4.f || seconds == 2.f || seconds == 1.5f || seconds == 1.f ? seconds : .2f, true, 1000);
    }
    for (float seconds : {2.f, 1.5f, 1.f, .25f}) {
        run(true, seconds, false, 1000);
        run(false, 1.f, false, 1000);
    }
    // The node of 10000 s keeps the picture white until another fade takes its place and ends it.
    run(true, .2f, true, 1000);
    run(false, 10000.f, true, 60);
    fire(nodes[1], false, .2f, true);
    for (int i = 1; i <= 6; ++i) CHECK(story.tick().amount < 1);
    CHECK(!w.get_bool(nodes[0], "bActive"));
    for (int i = 0; i < 3; ++i) story.tick();
    CHECK(!w.get_bool(nodes[1], "bActive"));
    CHECK_EQ(story.tick().amount, 0.f);
}

// The pictures of a hit, second by second, with the values of the PC. A struct that a class of the game states in part
// keeps the other members of its parent (0x01154cb0): fade in .2, focus -500, blur 1.
TEST(me_hurt_pictures_over_time) {
    const char *data = story_data(), *stage = std::getenv("ME_SP01_STAGE");
    if (!data || !stage) { amrtest::skip("needs ME_SP01_DATA and ME_SP01_STAGE"); return; }
    Story story(nullptr, data, stage);
    std::string why;
    CHECK(story.session.advance_to_playable_start(why));
    World& w = story.w();
    auto* manager = w.get_object(story.hud(), "EffectManager");
    auto* lens = w.get_object(manager, "DOFAndBloomPP");
    CHECK(manager && lens);
    struct Values { float in, peak, out, focus, amount; };
    const auto give = [&](Object* effect, const char* settings, const char* parameter, Values v) {
        auto* p = w.prop_of(effect, settings);
        auto* type = prop_struct_type(p);
        const auto set = [&](const char* name, float value) {
            if (auto* f = type->find_prop(names().make(name))) {
                auto* at = effect->props + p->offset + f->offset;
                float old;
                std::memcpy(&old, at, 4);
                if (old != value) std::printf("  loader: %s.%s.%s %g, PC %g\n", effect->cls->path().c_str(), settings, name, old, value);
                std::memcpy(at, &value, 4);
            }
        };
        set("FadeInDuration", v.in), set("Duration", v.peak), set("FadeOutDuration", v.out);
        set("FocusDistance", v.focus), set("MaxFarBlurAmount", v.amount);
        if (auto* f = type->find_prop(names().make("ParameterName")); f && parameter) {
            const Name name = names().make(parameter);
            std::memcpy(effect->props + p->offset + f->offset, &name, sizeof name);
        }
    };
    struct Hit {
        const char *name, *effect, *blur, *parameter;
        uint8_t kind;
        Values lens, picture;
    };
    const Hit hits[] = {
        {"bullet", "BulletHitEffect", "Blur", nullptr, 0, {.03f, .25f, .15f, -500, .95f}, {.1f, .5f, 1.5f}},
        {"taser", "TaserHitEffect", "Blur", "FXFScreen_TaserDamage", 1, {.2f, .7f, 2.5f, -500, 1}, {.1f, 2.3f, 1}},
        {"fence", "ElectricShockHitEffect", "Blur", "FXFScreen_TaserDamage", 2, {.2f, .7f, 2.5f, -500, .75f}, {.1f, .5f, 1}},
        {"explosion", "ExplosionDamageEffect", "Blur", nullptr, 3, {.2f, .7f, 2, -500, 1}, {.1f, .5f, 1.5f}},
        {"landing", "FallDamageEffect", "Blur", "FXFScreen_FallDamage", 4, {.2f, .12f, .75f, -500, 1}, {.03f, .12f, .75f}},
        {"blow", "MeleeHitEffect", "Blur", "FXFScreen_MeleeDamage", 5, {.06f, .3f, .85f, -500, 1}, {.06f, .06f, .4f}},
        {"flash", "FlashbangEffect", "Blur", "FXFScreen_FlashBangOutlineStrength", 6, {.2f, 1.5f, 3, -500, 1}, {.06f, .25f, 1}},
        {"flash near", "FlashbangEffect", "BlurHeavy", nullptr, 7, {1.2f, 3, 5, -500, 1}, {}},
    };
    for (const auto& hit : hits) {
        auto* effect = w.get_object(manager, hit.effect);
        give(effect, hit.blur, nullptr, hit.lens);
        if (hit.parameter) give(effect, "PPStrength", hit.parameter, hit.picture);
        // A weaker blur never takes the place of a stronger one: each kind starts here on a clean manager.
        w.set_float(manager, "HitEffectMaxFarBlurAmount", 0);
        w.set_float(manager, "SpazzElapse", 0);
        for (const char* timer : {"HitEffectBlurTimer", "HitEffectBlurFadeInTimer", "HitEffectBlurFadeOutTimer"}) w.set_float(manager, timer, 0);
        w.set_float(lens, "MaxFarBlurAmount", 0);
        w.set_float(lens, "FocusDistance", MeHitPicture{}.focus);
        w.set_float(story.pawn(), "TaserDamageLevel", 60);
        w.set_float(story.pawn(), "StunDamageLevel", 60);
        me_start_hit(w, manager, 20, hit.kind, 0);
        const float seconds = hit.lens.in + hit.lens.peak + hit.lens.out;
        float most = 0, flat = 0, colour = 0;
        std::vector<MeHitPicture> shots;
        for (int i = 1; i <= int(seconds * 30) + 12; ++i) {
            me_step_hud_effects(w, story.hud(), kStep, kStep);
            shots.push_back(me_hit_picture(w));
            const auto& p = shots.back();
            most = std::max(most, p.blur);
            if (p.blur > .01f && p.focus < -400) flat += kStep;  // no part of the picture is sharp any more
            colour = std::max({colour, p.taser, p.melee, p.fall, p.flash});
        }
        std::printf("%-10s blur %.2f, whole picture blurred %.2f s, over after %.2f s, colour %.2f; blur/focus", hit.name, most, flat, seconds, colour);
        for (size_t i = 2; i < shots.size(); i += std::max<size_t>(3, shots.size() / 8)) std::printf(" %.2f/%.0f", shots[i].blur, shots[i].focus);
        std::printf("\n");
        CHECK_NEAR(most, hit.lens.amount, 1e-5f);
        CHECK(flat >= hit.lens.peak - kStep);
        CHECK(shots.back().blur < .01f);
        if (hit.kind == 2) CHECK(colour > .3f);  // the fence has the colour of the taser
        if (hit.kind == 0) {
            // Three pictures of the PC program after a shot, 3, 7 and 12 ticks on: values read with them.
            CHECK_NEAR(shots[2].blur, .95f, 1e-4f);
            CHECK_NEAR(shots[2].focus, -500, .01f);
            CHECK_NEAR(shots[6].blur, .95f, 1e-4f);
            std::printf("  PC at 12 ticks: .5538/463; ours at 10, 11, 12, 13: %.4f/%.0f %.4f/%.0f %.4f/%.0f %.4f/%.0f\n", shots[9].blur, shots[9].focus,
                        shots[10].blur, shots[10].focus, shots[11].blur, shots[11].focus, shots[12].blur, shots[12].focus);
        }
    }
}
