#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/animtree.h"
#include "core/audio_runtime.h"
#include "core/kismet.h"
#include "core/me_runtime.h"
#include "core/me_world.h"
#include "test.h"
#include "vita/me_characters.h"

using namespace amr;

namespace {

struct AudioScope {
    AudioRuntimeOptions previous = audio_options();
    AudioScope() {
        AudioRuntimeOptions options;
        if (const char* banks = std::getenv("ME_AUDIO_BANKS"))
            options.asset_dir = std::string(banks) + "/FRA";
        audio_set_options(options);
    }
    ~AudioScope() { audio_set_options(previous); }
};

}  // namespace

TEST(me_training_sp00_combat_from_checkpoint) {
    const char* data = std::getenv("ME_SIM_PERF_PACK");
    const char* alc = std::getenv("ME_SIM_PERF_ALC");
    if (!data || !alc) return;
    AudioScope audio;
    MeRuntime runtime;
    if (!runtime.boot(data, "FRA", [](const auto&) {}, MeRuntime::Use::PrepareWorld))
        throw std::runtime_error("SP00 training boot failed");
    MeWorld session(runtime);
    std::string error;
    if (!session.prepare(alc, error)) throw std::runtime_error(error);
    MeProfile profile = default_me_profile();
    auto& hud = session.enable_hud(MeHudLanguage::FRA);
    hud.bind_profile(&profile);
    hud.set_resume_only(false);
    const auto game = session.start();
    if (!game.error.empty() || !game.pawn)
        throw std::runtime_error("SP00 training start failed " + game.error);
    auto& w = session.world;
    auto* player = game.player_controller;
    auto challenge = [&] { return w.get_byte(game.game, "ActiveMovementChallenge"); };
    auto controller = [&] { return w.get_object(game.game, "AiTutorialController"); };
    auto move = [&] { return w.get_byte(game.pawn, "MovementState"); };
    auto locked = [&] { return w.get_byte(player, "bIgnoreMoveInput") ||
                               w.get_byte(player, "bIgnoreLookInput"); };
    vita::MeCharacters cast;
    bool render = false;
    int frames = 0;
    auto step = [&](int count, uint32_t buttons = 0, uint8_t ly = 128,
                    uint8_t lx = 128, uint8_t rx = 128) {
        PadSample pad{};
        pad.dt = 1.f / 30.f;
        pad.buttons = buttons;
        pad.ly = ly;
        pad.lx = lx;
        pad.rx = rx;
        for (int i = 0; i < count; ++i) {
            hud.tick((frames + 1) * 1000 / 30 - frames * 1000 / 30);
            ++frames;
            if (!session.tick_pad(pad)) throw std::runtime_error("SP00 training unexpectedly paused");
            PlayerCameraPOV view;
            if (!session.player_view(view, error)) throw std::runtime_error(error);
            if (render) {
                if (!cast.capture(w)) throw std::runtime_error("SP00 training pose unavailable");
                const auto telemetry = session.hud_telemetry();
                hud.set_enemy_targeted(telemetry.enemy_targeted);
                hud.set_reaction_ratio(telemetry.reaction_active ? telemetry.reaction_ratio : 0.f);
            }
        }
    };
    // Finish the button tutorial first so no pending input action outlives
    // the checkpoint change.
    for (int i = 0; i < 720 && hud.state().prompt.find("[L]") == std::string::npos; ++i) step(1);
    step(20);
    step(5, MeL1);
    step(65);
    step(15, MeL2);
    step(12);
    CHECK(session.press_hud(MeHudKey::Select) == MeHudAction::Objectives);
    CHECK(session.press_hud(MeHudKey::Select) == MeHudAction::Resume);
    step(15);
    CHECK(challenge() == 1);
    if (const char* dir = std::getenv("ME_CHARACTER_DIR")) {
        if (!cast.load(w, dir, error)) throw std::runtime_error(error);
        render = true;
    }

    // The only challenge selection in the test. Every subsequent transition
    // must come from the hit and the authored tutorial graph.
    const int32_t index = 24;
    CHECK(w.event_parms(game.game, "StartMovementChallenge", [&](Function* fn, uint8_t* args) {
        auto* p = fn->find_prop(names().make("Index"));
        if (!p || p->pk != PropKind::Int) throw std::runtime_error("invalid challenge index");
        std::memcpy(args + p->offset, &index, sizeof index);
    }));
    CHECK(w.event(game.game, "ReStartCurrentMovementChallenge"));
    step(20);
    auto* ai = controller();
    auto* partner = w.get_object(ai, "Pawn");
    if (!w.is_live(ai) || !w.is_live(partner))
        throw std::runtime_error("SP00 combat factory did not launch");
    CHECK(w.get_object(partner, "Controller") == ai);
    CHECK(w.get_object(ai, "Enemy") == game.pawn);
    CHECK(w.get_float(ai, "EnemyDot") > .9f);
    CHECK(w.get_byte(partner, "MovementState") == 74 && locked());
    auto* node = w.get_object(partner, "CustomCannedNode3p");
    auto* tree = node ? animtree_runtime_for_object(w, node) : nullptr;
    if (!tree) throw std::runtime_error("missing combat demonstration tree");
    CHECK(tree->played_animation(node) == names().make("combattutorial_a1punch"));
    auto* clip = tree->custom_sequence(node);
    if (!clip) throw std::runtime_error("missing combat demonstration sequence");
    auto active_sequence = [&] {
        return w.get_object(tree->custom_sequence(node), "AnimSeq");
    };
    auto* demo = tree->find_sequence(names().make("combattutorial_a1punch"));
    CHECK(demo && active_sequence() == demo);
    // The placed cinematic runner is hidden now. The spawned pawn must
    // occupy its draw slot and supply the pose for its own demonstration.
    auto draw_partner = [&]() {
        CHECK(cast.visible[0]);
        CHECK(std::abs(w.time() - w.get_float(partner, "LastRenderTime")) < .001);
        std::vector<vita::AliceDrawVertex> arms(cast.upper.vertices.size());
        std::vector<vita::AliceDrawVertex> legs(cast.parts[0].vertices.size());
        std::vector<vita::AliceDrawVertex> body(cast.npcs[0].vertices.size());
        if (!cast.skin(arms.data(), legs.data(), body.data()))
            throw std::runtime_error("SP00 combat skinning failed");
        return body;
    };
    std::vector<vita::AliceDrawVertex> initial_pose;
    if (render) initial_pose = draw_partner();
    const float initial = tree->normalized_position(clip);
    step(15, MeSquare);
    CHECK(move() == 1 && locked() && tree->normalized_position(clip) > initial);
    if (render) {
        const auto next = draw_partner();
        bool moving = false;
        for (size_t i = 0; i < next.size(); ++i) {
            const auto& a = initial_pose[i];
            const auto& b = next[i];
            moving |= std::abs(a.x-b.x) + std::abs(a.y-b.y) + std::abs(a.z-b.z) > 1.f;
        }
        CHECK(moving);
    }
    for (int i = 0; i < 330 && locked(); ++i) step(1);
    CHECK(challenge() == 24 && !locked() && w.get_byte(partner, "MovementState") == 1);

    // A punch from the spawn point is short. Retrying must reuse the bot
    // (A != B) and take the second switch output without replaying the demo.
    step(3, MeSquare);
    CHECK(move() == 17);
    step(24);
    CHECK(challenge() == 24 && move() == 1);
    CHECK(w.event(game.game, "ReStartCurrentMovementChallenge"));
    step(20);
    CHECK(controller() == ai && w.get_object(ai, "Pawn") == partner);
    CHECK(!locked() && w.get_byte(partner, "MovementState") == 1);

    // With no cover to hide behind the partner must return to a real
    // combat idle between takes. A missing sequence renders the bind pose.
    auto combat_idle = [&]() {
        auto* idle = tree->find_sequence(names().make("StandMeleeIdle"));
        CHECK(idle);
        Object* selected = nullptr;
        for (auto* leaf : tree->nodes()) {
            if (idle && w.get_object(leaf, "AnimSeq") == idle && tree->node_weight(leaf) > .95f) {
                selected = leaf;
                break;
            }
        }
        CHECK(selected);
        return selected ? tree->normalized_position(selected) : -1.f;
    };
    auto* unarmed = tree->find_sequence(names().make("StandMeleeIdle"));
    const float retry_idle = combat_idle();

    // Normal punch, crouched punch, jump kick and slide kick. The melee
    // animations must actually touch their target for the course to advance.
    step(14, 0, 0);
    CHECK(combat_idle() != retry_idle);
    step(3, MeSquare);
    CHECK(move() == 17);
    step(105);
    CHECK(challenge() == 25 && !locked());
    step(8, MeL2, 0);
    step(3, MeL2 | MeSquare, 0);
    CHECK(move() == 63);
    step(5, MeL2);
    step(35);
    CHECK(challenge() == 26 && !locked());
    // A small right drift puts the last hit frame just inside the
    // authored 140-unit range, but outside it before pawn physics.
    step(18, 0, 0, 132);
    step(8, MeL1, 0);
    step(3, MeSquare, 0);
    CHECK(move() == 32);
    step(45);
    CHECK(challenge() == 27 && !locked());
    step(28, 0, 0);
    step(3, MeL2, 0);
    step(3, MeL2 | MeSquare, 0);
    CHECK(move() == 48);
    step(20, MeL2);
    step(90);
    CHECK(challenge() == 30 && locked());
    CHECK(tree->played_animation(node) == names().make("combattutorial_c1_reardisarm"));
    step(205);
    CHECK(challenge() == 30 && !locked() && controller() == ai);
    CHECK(tree->played_animation(node) == names().make("Stand"));
    CHECK(active_sequence() != demo && active_sequence() == tree->find_sequence(names().make("Stand")));
    if (render) {
        // An oblique approach used to trigger a second, incorrect "hit
        // from behind" reset as soon as the rear snatch reached its end.
        // The script rotates the partner before applying the hit.
        CHECK(w.get_float(ai, "EnemyDot") < -.7f);
        step(16, 0, 2, 158, 113);
        step(3, MeTriangle);
        CHECK(move() == 18 && w.get_byte(partner, "MovementState") == 36);
        CHECK(tree->played_animation(node) == names().make("SnatchBack"));
        CHECK(w.get_bool(partner, "bIsUsingRootRotation"));
        // The extra SP00 set overrides the shorter OneHanded_Common clip.
        // Both views of the disarm finish together, and the player's hand
        // must actually move after the initial blend into the action.
        auto* body = w.get_object(game.pawn, "CustomFullBodyNode1p");
        auto* first = body ? animtree_runtime_for_object(w, body) : nullptr;
        auto* back = first ? first->find_sequence(names().make("SnatchBack")) : nullptr;
        if (!back || !back->outer) throw std::runtime_error("missing first-person SnatchBack");
        CHECK(back->outer->name == names().make("AS_BF_SP00_Celeste_Character1p"));
        CHECK_NEAR(w.get_float(back, "SequenceLength"), w.get_float(active_sequence(), "SequenceLength"), .001f);
        CHECK(std::any_of(first->nodes().begin(), first->nodes().end(), [&](auto* n) {
            return w.get_object(n, "AnimSeq") == back && w.get_bool(n, "bPlaying");
        }));
        Vec3 start_hand{};
        float travel = 0;
        int elapsed = 0;
        while (elapsed < 150 && move() == 18) {
            CHECK(!w.get_object(game.pawn, "Weapon"));
            if (elapsed >= 12 && elapsed < 60) {
                Vec3 hand{};
                CHECK(first->bone_transform(names().make("RightHand"), 1, &hand, nullptr));
                if (elapsed == 12) start_hand = hand;
                travel = std::max(travel, std::abs(hand.x-start_hand.x) + std::abs(hand.y-start_hand.y) +
                                          std::abs(hand.z-start_hand.z));
            }
            step(1);
            ++elapsed;
        }
        CHECK(travel > 10.f);
        CHECK(elapsed < 150 && w.get_byte(partner, "MovementState") != 36);
        auto* pistol = w.get_object(game.pawn, "Weapon");
        if (!w.is_live(pistol)) throw std::runtime_error("missing pistol after SnatchBack");
        CHECK(!w.get_object(partner, "Weapon"));
        step(150 - elapsed);
        CHECK(challenge() == 30 && !locked() && move() == 1);
        CHECK(w.get_float(ai, "EnemyDot") > .7f);
        CHECK(w.get_object(game.pawn, "Weapon") == pistol);
        // Invoke the cooked signature against the live sparring partner.
        // Misses preserve both out parameters, pitch assistance only writes distance.
        const auto center = w.get_vec(partner, "Location");
        auto origin = [&](Vec3 offset) {
            return Vec3{center.x - offset.x, center.y - offset.y, center.z - offset.z};
        };
        auto pick = [&](Vec3 offset, Vec3 dir, float range, Object* expected,
                        float expected_aim, float expected_distance,
                        float min_aim = .95f, Class* target_class = nullptr) {
            const auto start = origin(offset);
            auto field = [](Function* fn, const char* key) {
                auto* p = fn->find_prop(names().make(key));
                if (!p) throw std::runtime_error(key);
                return p->offset;
            };
            CHECK(w.event_parms(player, "PickTarget", [&](Function* fn, uint8_t* args) {
                put_object(args + field(fn, "TargetClass"), target_class);
                put_float(args + field(fn, "bestAim"), min_aim);
                put_float(args + field(fn, "bestDist"), -1.f);
                std::memcpy(args + field(fn, "FireDir"), &dir, sizeof dir);
                std::memcpy(args + field(fn, "projStart"), &start, sizeof start);
                put_float(args + field(fn, "MaxRange"), range);
            }, [&](Function* fn, const uint8_t* args) {
                Object* result;
                float aim, distance;
                std::memcpy(&result, args + field(fn, "ReturnValue"), sizeof result);
                std::memcpy(&aim, args + field(fn, "bestAim"), sizeof aim);
                std::memcpy(&distance, args + field(fn, "bestDist"), sizeof distance);
                CHECK(result == expected);
                CHECK_NEAR(aim, expected_aim, .0001f);
                CHECK_NEAR(distance, expected_distance, .001f);
            }, true));
        };
        pick({100,0,0}, {1,0,0}, 200, partner, 1.f, 100.f, .95f, partner->cls);
        pick({100,0,0}, {1,0,0}, 200, nullptr, .95f, -1.f, .95f, game.pawn->cls);
        pick({100,0,0}, {1,0,0}, 200, nullptr, 1.f, -1.f, 1.f);
        pick({100,0,0}, {.9f,0,.43589f}, 200, partner, .95f, 100.f);
        pick({100,0,0}, {.9f,.43589f,0}, 200, nullptr, .95f, -1.f);
        pick({100,0,0}, {.8f,0,.6f}, 200, nullptr, .95f, -1.f);
        // A near-vertical shot has no reliable yaw for pitch assistance.
        pick({80,0,60}, {.00005f,0,1}, 200, nullptr, .75f, -1.f, .75f);
        pick({}, {1,0,0}, 200, nullptr, .95f, -1.f);
        pick({100,0,0}, {-1,0,0}, 200, nullptr, .95f, -1.f);
        pick({100,0,0}, {1,0,0}, 100, nullptr, .95f, -1.f);
        // Verify the obstruction itself as well as the result. A pitch
        // fallback tests the centre first, a direct hit tests the eyes first.
        const Vec3 eyes{center.x, center.y, center.z + w.get_float(partner, "BaseEyeHeight")};
        const Vec3 low_cover{1000,0,-25}, high_cover{0,3200,100};
        CHECK(session.collision.trace(origin(low_cover), center).hit);
        CHECK(!session.collision.trace(origin(low_cover), eyes).hit);
        pick(low_cover, {.9f,0,.43589f}, 1200, partner, .95f, std::hypot(low_cover.x, low_cover.z));
        CHECK(!session.collision.trace(origin(high_cover), center).hit);
        CHECK(session.collision.trace(origin(high_cover), eyes).hit);
        const float distance = std::hypot(high_cover.y, high_cover.z);
        pick(high_cover, {0,1,0}, 3500, partner, high_cover.y / distance, distance);
        // Both rays cross the roof from below.
        CHECK(session.collision.trace(origin({0,0,300}), center).hit);
        CHECK(session.collision.trace(origin({0,0,300}), eyes).hit);
        pick({0,0,300}, {0,0,1}, 400, nullptr, .95f, -1.f);

        auto read_int = [&](Object* actor, const char* key) {
            auto* p = w.prop_of(actor, key);
            if (!p || p->pk != PropKind::Int) throw std::runtime_error(key);
            int32_t count;
            std::memcpy(&count, actor->props + p->offset, sizeof count);
            return count;
        };
        auto* shells = w.get_object(pistol, "ShellEjectEmitter");
        CHECK(w.is_live(shells) && w.get_bool(shells, "bHidden"));
        const auto health = read_int(partner, "Health");
        auto fire = [&](bool hold) {
            const auto before = read_int(pistol, "AmmoCount");
            step(3, MeSquare);
            CHECK(!w.get_bool(shells, "bHidden"));
            // HideShellEject is a delayed script callback. Keep the weapon
            // until it actually fires, including while Square is still down.
            for (int i = 0; i < 120 && !w.get_bool(shells, "bHidden"); ++i)
                step(1, hold ? MeSquare : 0u);
            CHECK(w.get_bool(shells, "bHidden"));
            CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
            step(1);
            CHECK_EQ(read_int(pistol, "AmmoCount"), before - 1);
            CHECK_EQ(read_int(partner, "Health"), health);
            CHECK(challenge() == 30 && !locked() && w.get_object(game.pawn, "Weapon") == pistol);
        };
        // Aim to either side. A second press must reuse the shell emitter
        // and fire once even if held through its entire hide timer.
        step(15, 0, 128, 128, 255);
        fire(false);
        step(30, 0, 128, 128, 0);
        fire(true);
        step(3, MeTriangle);
        step(90);
        CHECK(!w.get_object(game.pawn, "Weapon"));
        CHECK(challenge() == 31 && !locked() && w.get_object(ai, "Enemy") == game.pawn);

        // Wait inside the authored melee window, take the weapon again,
        // then let the tutorial start the reaction-time exercise.
        step(14, 0, 0);
        step(17);
        CHECK(w.get_byte(partner, "MovementState") == 17);
        CHECK(tree->played_animation(node) == names().make("MeleeStart"));
        CHECK(active_sequence() == tree->find_sequence(names().make("MeleeStart")));
        CHECK(hud.state().disarm_window);
        step(3, MeTriangle);
        CHECK(move() == 18 && tree->played_animation(node) == names().make("SnatchFwd"));
        step(210);
        CHECK(challenge() == 33 && !locked());
        step(70);
        // The C2 set supplies another StandMeleeIdle on this same tree.
        CHECK(tree->find_sequence(names().make("StandMeleeIdle")) != unarmed);
        const float reaction_idle = combat_idle();
        step(20);
        CHECK(combat_idle() != reaction_idle);
        CHECK(w.get_float(player, "ReactionTimeEnergy") >= 100.f);
        step(14, 0, 0);
        step(3, MeR2);
        // At normal speed the attack would already have connected.
        step(30);
        CHECK(w.get_bool(player, "bReactionTime"));
        CHECK_NEAR(w.get_float(w.world_info(), "TimeDilation"), .25f, .001f);
        CHECK_NEAR(w.get_float(w.world_info(), "DeltaSeconds"), 1.f / 120.f, .0001f);
        CHECK(w.get_byte(partner, "MovementState") == 17);
        CHECK(hud.state().disarm_window && hud.state().reaction_ratio > 0.f);
        step(3, MeTriangle);
        CHECK(move() == 18 && tree->played_animation(node) == names().make("SnatchFwd"));
        step(340);
        CHECK(challenge() == 0 && locked());
        CHECK_NEAR(w.get_float(w.world_info(), "TimeDilation"), 1.f, .001f);
        w.kismet()->set_trace(true);
        step(390);
        CHECK(!locked());
        const auto& events = w.kismet()->trace_lines();
        CHECK(std::any_of(events.begin(), events.end(), [](const auto& event) {
            return event.second.find("activate TdGame.SeqAct_TdTutorialCompleted ") != std::string::npos;
        }));
    }
    CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
}
