#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <string>

#include "core/actor_collision.h"
#include "core/me_sp01.h"
#include "core/ue_math.h"
#include "test.h"

using namespace amr;

namespace {
int angle_delta(int current, int previous) {
    return ((current - previous + 32768) & 65535) - 32768;
}

TEST(me_controls_30fps_vita_stick_response) {
    for (int i = 0; i < 360; ++i) {
        const float angle = i * 6.283185307f / 360.f;
        const float x = std::cos(angle), y = std::sin(angle);
        float previous = 0;
        for (float r : {0.f, .1f, .25f, .5f, .75f, 1.f}) {
            const auto v = me_stick(r*x, r*y);
            const float length = std::hypot(v[0], v[1]);
            CHECK_NEAR(length, std::max(0.f, (r - .15f) / .85f), 1.e-6);
            CHECK_NEAR(v[0]*y - v[1]*x, 0.f, 1.e-6);
            if (r >= .25f) CHECK(length > previous);
            previous = length;
        }
    }
    const auto corner = me_stick(-1, 1);
    CHECK_NEAR(std::hypot(corner[0], corner[1]), 1.f, 1.e-6);
    CHECK(corner[0] < 0 && corner[1] > 0);
    // Standalone bindings retain their specified axial cut and Y convention.
    CHECK_EQ(float(pad_binding_axis(160, false, .3f)), 0.f);
    CHECK_EQ(float(pad_binding_axis(0, true, .3f)), 1.f);
}

// Use the same physical samples and script path in both maps. UE3 measures
// rotation in 65536 units per revolution and truncates each tick to an int.
template<class Tick>
void exercise_sticks(World& w, Tick tick) {
    auto* player = w.local_player();
    auto* pc = player->controller();
    auto* input = player->player_input();
    auto* pawn = w.get_object(pc, "Pawn");
    auto rotation = [&] { return w.get_rot(pc, "Rotation"); };
    auto location = [&] { return w.get_vec(pawn, "Location"); };
    CHECK(!w.get_byte(pc, "bIgnoreMoveInput") && !w.get_byte(pc, "bIgnoreLookInput"));
    CHECK(!w.get_bool(pc, "bCinematicMode"));
    // PlayerInput scales look by GetFOVAngle. After_Intro replaces the
    // pawn and its first camera update changes the default lens to 85.
    tick(PadSample{1.f / 30});
    std::array<float, 4> yaw_rate{}, pitch_rate{};
    for (int hz : {60, 30}) {
        PadSample idle;
        idle.dt = 1.f / hz;
        float last_forward = 0, last_strafe = 0, last_turn = 0, last_look = 0;
        for (int i = 0; i < 4; ++i) {
            const int deflection = 32 * (i + 1);
            for (int side : {0, 1}) {
                PadSample pad = idle;
                if (side) pad.lx = pad.ry = 128 - deflection;
                else pad.ly = pad.rx = 128 - deflection;
                for (int frame = 0; frame < 4; ++frame) {
                    const auto before = rotation();
                    tick(pad);
                    const auto after = rotation();
                    const float raw = w.get_float(input, side ? "RawJoyRight" : "RawJoyUp");
                    const float look = w.get_float(input, side ? "RawJoyLookUp" : "RawJoyLookRight");
                    const float move = w.get_float(input, side ? "aStrafe" : "aForward");
                    const float delta = w.get_float(input, side ? "aLookUp" : "aTurn");
                    CHECK_NEAR(raw, (side ? -1 : 1) * ((i+1)*.25f - .15f) / .85f, 1.e-5);
                    CHECK_NEAR(look, -std::fabs(raw), 1.e-5);
                    CHECK_NEAR(move, raw, 1.e-5);
                    CHECK(side ? angle_delta(after.pitch, before.pitch) > 0
                               : angle_delta(after.yaw, before.yaw) < 0);
                    auto& rate = side ? pitch_rate[i] : yaw_rate[i];
                    if (hz == 60 && !frame) rate = delta * hz;
                    CHECK_NEAR(delta * hz, rate, .1f);
                    if (!frame) {
                        auto& prev_move = side ? last_strafe : last_forward;
                        auto& prev_look = side ? last_look : last_turn;
                        CHECK(std::fabs(move) > prev_move && std::fabs(delta) > prev_look);
                        prev_move = std::fabs(move);
                        prev_look = std::fabs(delta);
                    }
                }
                // Reverse both sticks, keeping the probes on the same roof.
                pad = idle;
                (side ? pad.ry : pad.rx) = std::min(255, 128 + deflection);
                (side ? pad.lx : pad.ly) = std::min(255, 128 + deflection);
                for (int n = 0; n < 4; ++n) tick(pad);
                for (int n = 0; n < hz / 2; ++n) tick(idle);
            }
        }
    }

    PadSample pad;
    pad.dt = 1.f / 30;
    pad.rx = 255;
    int turned = 0;
    for (int i = 0; i < 240 && turned < 65536; ++i) {
        const auto before = rotation();
        tick(pad);
        const int change = angle_delta(rotation().yaw, before.yaw);
        CHECK(change > 0 && change < 2048);
        turned += change;
    }
    CHECK(turned >= 65536);
    pad.rx = 128;
    // Alternate opposing directions to stay clear of parapets.
    for (int i : {0, 4, 2, 6, 1, 5, 3, 7}) {
        const float angle = i * .785398163f;
        const float forward = std::cos(angle), right = std::sin(angle);
        const auto start = location();
        float x[3], y[3], z[3];
        rot_axes(0, rotation().yaw, 0, x, y, z);
        pad.ly = 128 - int(std::round(80 * forward));
        pad.lx = 128 + int(std::round(80 * right));
        for (int n = 0; n < 6; ++n) tick(pad);
        const auto end = location();
        const float along = (end.x-start.x)*(forward*x[0] + right*y[0]) +
                            (end.y-start.y)*(forward*x[1] + right*y[1]);
        if (along <= 3.f)
            std::printf("    heading %d travel %.1f from %.1f %.1f to %.1f %.1f\n",
                        i, along, start.x, start.y, end.x, end.y);
        CHECK(along > 3.f);
        pad.ly = pad.lx = 128;
        for (int n = 0; n < 24; ++n) tick(pad);
    }
    CHECK(w.get_object(pc, "Pawn") == pawn);
    CHECK(w.event_errors().empty());
    CHECK(w.vm().missing_natives().empty());
}

TEST(me_controls_30fps_sp00_intro_and_gap) {
    const char* pack = std::getenv("ME_SIM_PERF_PACK");
    const char* alc = std::getenv("ME_SIM_PERF_ALC");
    if (!pack || !alc) return;
    MeRuntime runtime;
    if (!runtime.boot(pack, "FRA", [](const std::string&) {}, MeRuntime::Use::PrepareWorld))
        throw std::runtime_error("SP00 boot failed");
    MeWorld session(runtime);
    std::string why;
    if (!session.prepare(alc, why)) throw std::runtime_error(why);
    auto& w = session.world;
    w.configure_touch_broadphase(TouchBroadphaseMode::On);
    auto& hud = session.enable_hud(MeHudLanguage::FRA);
    const auto game = session.start();
    if (!game.error.empty() || !game.pawn) throw std::runtime_error("SP00 start " + game.error);
    auto* pc = game.player_controller;
    auto track = [&] { return w.get_byte(game.game, "ActiveMovementChallenge"); };
    auto rotation = [&] { return w.get_rot(pc, "Rotation"); };
    auto location = [&] { return w.get_vec(w.get_object(pc, "Pawn"), "Location"); };
    auto view = [&] {
        PlayerCameraPOV pov;
        if (!session.player_view(pov, why)) throw std::runtime_error(why);
        return pov;
    };
    double ms = 0;
    auto tick = [&](const PadSample& pad) {
        ms += pad.dt * 1000.;
        hud.tick(uint32_t(ms));
        ms -= uint32_t(ms);
        if (!session.tick_pad(pad)) throw std::runtime_error("lost SP00 gameplay tick");
    };
    auto hold = [&](int count, int ly = 128, int rx = 128, uint32_t buttons = 0) {
        PadSample pad;
        pad.dt = 1.f / 30;
        pad.ly = ly;
        pad.rx = rx;
        pad.buttons = buttons;
        for (int i = 0; i < count; ++i) tick(pad);
    };
    for (int i = 0; i < 600 && hud.state().prompt.find("[L]") == std::string::npos; ++i) hold(1);
    CHECK_EQ(track(), 36);
    const auto start = location();
    const int yaw = rotation().yaw;
    hold(12, 0, 255);
    CHECK(w.get_byte(pc, "bIgnoreMoveInput") && !w.get_byte(pc, "bIgnoreLookInput"));
    CHECK_EQ(w.get_float(game.player_input, "RawJoyUp"), 1.f);
    CHECK_EQ(w.get_float(game.player_input, "aForward"), 0.f);
    CHECK(angle_delta(rotation().yaw, yaw) > 0);
    hold(12, 0, 0);
    hold(4500, 0);
    CHECK_NEAR(location().x, start.x, 1.f);
    CHECK_NEAR(location().y, start.y, 1.f);
    CHECK_EQ(track(), 36);
    hold(6, 128, 128, MeL1);
    hold(60);
    CHECK(hud.state().prompt.find("[R]") != std::string::npos);
    hold(12, 128, 128, MeL2);
    hold(15);
    CHECK(hud.state().prompt.find("[SELECT]") != std::string::npos);
    CHECK(session.press_hud(MeHudKey::Select) == MeHudAction::Objectives);
    CHECK_EQ(track(), 0);
    CHECK(session.press_hud(MeHudKey::Select) == MeHudAction::Resume);
    hold(12);
    CHECK_EQ(track(), 1);
    CHECK(!w.get_byte(pc, "bIgnoreMoveInput"));

    // Run to the lip, turn right past the obstruction and miss the jump.
    // The log's -3324 is the eye, not the pawn origin. Let ResetPlayer
    // restore both rotations once, then ensure idle never resets control.
    hold(1, 128, 167);
    hold(210, 0);
    CHECK(location().x > -1500);
    const auto lip = location();
    hold(30, 128, 188);
    hold(30, 0);
    const auto edge = location();
    std::printf("    SP00 lip %.1f %.1f edge %.1f %.1f yaw %d\n",
                lip.x, lip.y, edge.x, edge.y, rotation().yaw);
    bool fell = false, respawned = false;
    for (int n = 0; n < 210; ++n) {
        PadSample pad;
        pad.dt = 1.f / 30;
        if (n < 30) pad.lx = 255;
        tick(pad);
        const auto pos = location();
        if (pos.z < 5600) fell = true;
        if (fell && std::fabs(pos.x + 3332.3f) < 2 && pos.z > 5840) {
            respawned = true;
            break;
        }
    }
    CHECK(fell && respawned);
    if (!respawned) return;
    // Allow the 0.2 s fallinguncontrolled blend-out to settle after respawn.
    hold(10);
    const auto eye = view().location;
    CHECK_NEAR(eye.x, -3328, 10);
    CHECK_NEAR(eye.y, -7914.6f, 4);
    CHECK_NEAR(eye.z, 5915, 6);
    CHECK_EQ(track(), 1);
    // At owner frames 7201 and 7501 the animated eye moves away from
    // neutral and back. Sample the controller independently throughout.
    const auto spawn = rotation();
    int max_idle_pitch = 0;
    for (int i = 0; i < 1365; ++i) {
        hold(1);
        const auto control = rotation();
        // Ignore at most 2 Unreal rotation units (~0.01 deg) of exponential
        // post-fall pitch decay toward zero while still catching real drift.
        if (angle_delta(control.yaw, spawn.yaw) || std::abs(angle_delta(control.pitch, spawn.pitch)) > 2)
            throw std::runtime_error("SP00 idle changed control rotation");
        max_idle_pitch = std::max(max_idle_pitch, std::abs(angle_delta(view().rotation.pitch, control.pitch)));
    }
    std::printf("    SP00 respawn eye %.1f %.1f %.1f idle pitch excursion %d\n",
                eye.x, eye.y, eye.z, max_idle_pitch);
    PadSample look;
    look.dt = 1.f / 30;
    look.rx = 192;
    look.ry = 64;
    const auto before = rotation();
    for (int i = 0; i < 15; ++i) tick(look);
    const auto aimed = rotation();
    CHECK(angle_delta(aimed.yaw, before.yaw) > 0 && angle_delta(aimed.pitch, before.pitch) > 0);
    for (int i = 0; i < 300; ++i) {
        hold(1);
        CHECK_EQ(angle_delta(rotation().yaw, aimed.yaw), 0);
        CHECK_EQ(angle_delta(rotation().pitch, aimed.pitch), 0);
    }
    const auto camera = view().rotation;
    CHECK_NEAR(angle_delta(camera.yaw, aimed.yaw), 0, 50);
    CHECK_NEAR(angle_delta(camera.pitch, aimed.pitch), 0, 50);
    exercise_sticks(w, tick);
}

TEST(me_controls_30fps_sp01_after_intro) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data || !stage) return;
    const std::string root(stage);
    const auto levels = sp01::read_levels(root + "/zone0.levels");
    MeRuntime runtime;
    sp01::boot(runtime, data, root + "/plain", levels, "FRA");
    sp01::Session session(runtime);
    session.prepare(levels, root);
    session.enable_hud(MeHudLanguage::FRA);
    const auto game = session.start();
    if (!game.error.empty()) throw std::runtime_error(game.error);
    std::string why;
    if (!session.advance_to_playable_start(why)) throw std::runtime_error(why);
    CHECK(session.active_checkpoint() == "After_Intro");
    exercise_sticks(session.scene.world, [&](const PadSample& pad) {
        if (!session.tick(pad)) throw std::runtime_error("lost SP01 gameplay tick");
    });
}
}  // namespace
