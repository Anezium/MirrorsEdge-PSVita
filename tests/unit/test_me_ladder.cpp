#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>

#include "core/actor_collision.h"
#include "core/animtree.h"
#include "core/me_runtime.h"
#include "core/me_world.h"
#include "core/movement.h"
#include "core/particle_source.h"
#include "core/props.h"
#include "test.h"

using namespace amr;

namespace {
ScriptArray array(World& w, Object* o, const char* field, size_t stride) {
    auto* p = w.prop_of(o, field);
    auto* inner = p && p->pk == PropKind::Array ? prop_inner(p) : nullptr;
    if (!inner || prop_element_stride(inner) != stride) throw std::runtime_error(field);
    ScriptArray a;
    std::memcpy(&a, o->props + p->offset, sizeof a);
    if (!a.data || !a.num) throw std::runtime_error(field);
    return a;
}

// Query the PC functions through the same VM registration as the moves.
template<class R, class A = int32_t>
R query(World& w, Object* volume, const char* name, A arg = {}) {
    R result{};
    const bool ok = w.event_parms(volume, name, [&](Function* fn, uint8_t* args) {
        for (auto* p : fn->own_props) {
            if (!(p->prop_flags & CPF_Parm) || (p->prop_flags & CPF_ReturnParm)) continue;
            if (p->size() != sizeof arg) throw std::runtime_error(name);
            std::memcpy(args + p->offset, &arg, sizeof arg);
        }
    }, [&](Function* fn, const uint8_t* args) {
        auto* p = fn->return_prop;
        if (!p || p->size() != sizeof result) throw std::runtime_error(name);
        std::memcpy(&result, args + p->offset, sizeof result);
    }, true);
    if (!ok) throw std::runtime_error(name);
    return result;
}

void check_position(Vec3 actual, Vec3 expected) {
    CHECK_NEAR(actual.x, expected.x, .05);
    CHECK_NEAR(actual.y, expected.y, .05);
    CHECK_NEAR(actual.z, expected.z, .05);
}

PadSample stick(int ly = 128, uint32_t buttons = 0, int lx = 128, int rx = 128) {
    PadSample pad;
    pad.ly = ly;
    pad.buttons = buttons;
    pad.lx = lx;
    pad.rx = rx;
    return pad;
}

struct LadderRun {
    MeWorld& session;
    World& w;
    Object* pawn;
    Object* pc;
    int hz;
    Object** moves;
    Vec3 body;

    Object* actor(const char* name) {
        auto* a = w.linker().find(std::string("Tutorial_p.TheWorld.PersistentLevel.") + name);
        if (!w.is_live(a)) throw std::runtime_error(name);
        return a;
    }
    int state() const { return w.get_byte(pawn, "MovementState"); }
    Vec3 pos() const { return w.get_vec(pawn, "Location"); }

    void check_contact(const char* name) {
        auto* cp = actor(name);
        const auto contacts = actor_contacts(w, pawn);
        CHECK(shapes_overlap(actor_shape(w, pawn), actor_shape(w, cp)));
        CHECK(std::find(contacts.touching.begin(), contacts.touching.end(), cp) != contacts.touching.end());
    }

    // Each run is placed relative to a real brush once. From there the
    // controller, move manager and collision world see only Vita pad samples.
    void start(Object* volume, float front, float lateral, float z, int yaw, bool floor) {
        const auto origin = w.get_vec(volume, "Start"), n = w.get_vec(volume, "WallNormal");
        auto rot = w.get_rot(volume, "Rotation");
        rot.yaw += yaw;
        w.set_vec(pawn, "Location", {origin.x + n.x*front - n.y*lateral,
                                     origin.y + n.y*front + n.x*lateral, z});
        w.set_rot(pawn, "Rotation", rot);
        w.set_rot(pawn, "DesiredRotation", rot);
        w.set_rot(pc, "Rotation", rot);
        if (floor && !place_pawn_on_floor(w, pawn)) throw std::runtime_error("missing SP00 approach floor");
    }

    // Timings use 30 Hz frames so both rates receive the same input duration.
    void play(int frames, PadSample pad = {}, int until = -1) {
        pad.dt = 1.f / hz;
        for (int i = 0; i < frames * hz / 30 && state() != until; ++i) {
            if (!session.tick_pad(pad)) throw std::runtime_error("SP00 ladder tick paused");
            if (!w.event_errors().empty()) throw std::runtime_error(w.event_errors().begin()->first);
            if (!w.vm().missing_natives().empty()) throw std::runtime_error(*w.vm().missing_natives().begin());
        }
        if (until >= 0 && state() != until)
            throw std::runtime_error("SP00 " + std::to_string(hz) + " Hz, expected move " +
                                     std::to_string(until) + ", got " + std::to_string(state()));
    }

    void mounted(Object* volume) {
        CHECK_EQ(state(), 21);
        CHECK(w.get_object(moves[21], "Ladder") == volume);
        CHECK(!w.get_object(moves[22], "Ladder"));
        CHECK(!w.get_object(pawn, "ActiveMovementVolume"));
        CHECK(w.get_bool(pawn, "bCollideWorld") && w.get_bool(pawn, "bBlockActors"));
        CHECK_NEAR(actor_shape(w, pawn).half_extent.x, body.x - 5, .01);
        CHECK(std::abs(int16_t(w.get_rot(pawn, "Rotation").yaw - w.get_rot(volume, "Rotation").yaw)) <= 1);
        const auto hold = pos();
        play(12);
        check_position(pos(), hold);
        check_position(w.get_vec(pawn, "Velocity"), {});
    }

    void check_climb_pose(int child, const char* first, const char* third = nullptr) {
        for (bool local : {true, false}) {
            const char* field = local ? "CustomFullBodyNode1p" : "CustomFullBodyNode3p";
            auto* tree = animtree_runtime_for_object(w, w.get_object(pawn, field));
            if (!tree) throw std::runtime_error("missing climb tree");
            CHECK(std::any_of(tree->nodes().begin(), tree->nodes().end(), [&](Object* node) {
                return apt::is_a(node, "TdAnimNodeClimb") && tree->node_weight(node) > .99f &&
                       apt::property(node, "ActiveChildIndex").as<int32_t>(PropKind::Int, -1) == child;
            }));
            const auto expected = names().make(local || !third ? first : third);
            CHECK(std::any_of(tree->nodes().begin(), tree->nodes().end(), [&](auto* leaf) {
                return w.get_name(leaf, "AnimSeqName") == expected && w.get_object(leaf, "AnimSeq") &&
                       tree->node_weight(leaf) > .99f;
            }));
        }
    }

    void check_pipe_pose() {
        CHECK_EQ(w.get_byte(pawn, "LadderType"), 1);
        if (w.get_bool(pawn, "bClimbLeftHand")) check_climb_pose(3, "PipeClimbUpLeftHandStill");
        else check_climb_pose(4, "PipeClimbUpRightHandStill");
    }

    void check_rung(Object* move, Vec3 rung) const {
        // The script targets the exact rung and stops once the remaining
        // 3D distance is at most two units (TdMove, 0x011fce2c).
        check_position(w.get_vec(move, "PreciseLocation"), rung);
        CHECK(!w.get_bool(move, "bUsePreciseLocation"));
        const auto p = pos();
        const float dx = p.x - rung.x, dy = p.y - rung.y, dz = p.z - rung.z;
        CHECK(dx*dx + dy*dy + dz*dz <= 4.f);
        check_position(w.get_vec(pawn, "Velocity"), {});
    }

    void released() {
        CHECK(!w.get_object(moves[21], "Ladder") && !w.get_object(moves[22], "Ladder"));
        CHECK(!w.get_bool(pawn, "bClimbDownFast"));
        CHECK(!w.get_byte(pc, "bIgnoreMoveInput") && !w.get_byte(pc, "bIgnoreLookInput"));
        CHECK(!w.get_bool(pawn, "bIsUsingRootMotion") && !w.get_bool(pawn, "bIsUsingRootRotation"));
        CHECK(w.get_bool(pawn, "bCollideWorld") && w.get_bool(pawn, "bBlockActors"));
        check_position(actor_shape(w, pawn).half_extent, body);
        CHECK_EQ(state(), 1);
        CHECK(pawn_movement_info(pawn).on_floor);
    }
};

template<class F>
void at_both_rates(F scenario) {
    const char* data = std::getenv("ME_SP00_DATA");
    const char* alc = std::getenv("ME_SP00_ALC");
    if (!data && !alc) return;
    if (!data || !alc) throw std::runtime_error("both ME_SP00_DATA and ME_SP00_ALC are required");
    for (int hz : {30, 60}) {
        MeRuntime runtime;
        if (!runtime.boot(data, "INT", [](const auto&) {}, MeRuntime::Use::PrepareWorld))
            throw std::runtime_error("SP00 ladder boot failed");
        MeWorld session(runtime);
        std::string why;
        if (!session.prepare(alc, why)) throw std::runtime_error(why);
        const auto game = session.start();
        auto& w = session.world;
        if (!game.error.empty() || !game.pawn || !game.player_input || !game.player_controller)
            throw std::runtime_error("SP00 ladder start failed " + game.error);
        const auto moves = array(w, game.pawn, "Moves", sizeof(Object*));
        if (moves.num <= 31) throw std::runtime_error("missing SP00 traversal moves");
        LadderRun t{session, w, game.pawn, game.player_controller, hz, static_cast<Object**>(moves.data),
                    actor_shape(w, game.pawn).half_extent};
        t.play(30);
        scenario(t);
        CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
    }
}

Vec3 last_grip(World& w, Object* ladder) {
    const auto a = array(w, ladder, "PawnLadderLocations", sizeof(Vec3));
    const bool pipe = w.get_byte(ladder, "LadderType") == 1;
    const int last = a.num - (pipe ? 4 : 1);
    CHECK_EQ(query<int>(w, ladder, "GetLastStep"), last);
    const Vec3 raw = static_cast<Vec3*>(a.data)[last];
    const Vec3 n = w.get_vec(ladder, "WallNormal"), d = w.get_vec(ladder, "MoveDirection");
    const float xy = w.get_float(ladder, pipe ? "XYOffsetPipe" : "XYOffsetLadder");
    const float z = w.get_float(ladder, pipe ? "ZOffsetPipe" : "ZOffsetLadder");
    const auto grip = query<Vec3>(w, ladder, "GetLadderLocation", last);
    check_position(grip, {raw.x + d.x*z - n.x*xy, raw.y + d.y*z - n.y*xy, raw.z + d.z*z - n.z*xy});
    CHECK_EQ(query<int>(w, ladder, "GetClosestStep", grip.z), last);
    CHECK_EQ(query<int>(w, ladder, "GetClosestStepUp", grip.z), std::min(last + 1, a.num - 1));
    CHECK_EQ(query<int>(w, ladder, "GetClosestStepDown", grip.z), last - 1);
    const auto prev = query<Vec3>(w, ladder, "GetLadderLocation", last - 1);
    CHECK_EQ(query<int>(w, ladder, "GetClosestStep", (grip.z + prev.z)*.5f), last - 1);
    const auto top = query<Vec3>(w, ladder, "GetLadderLocation", a.num + 1);
    CHECK_EQ(query<int>(w, ladder, "GetClosestStep", top.z), a.num - 1);
    CHECK_EQ(query<int>(w, ladder, "GetClosestStepDown", top.z + 1), last);
    return grip;
}

void transfer_to_pipe(LadderRun& t, Object* target, bool look) {
    auto& w = t.w;
    if (look) {
        t.play(12, stick(128, 0, 128, 0));
        t.play(8);
        const auto yaw = w.get_rot(t.pc, "Rotation").yaw - w.get_rot(t.pawn, "Rotation").yaw;
        CHECK(int16_t(yaw) < -8192);
    }
    t.play(3, stick(128, MeL1, look ? 128 : 0));
    CHECK_EQ(t.state(), 31);
    CHECK_EQ(w.get_byte(t.moves[31], "TransferHint"), look ? 0 : 1);
    CHECK(w.get_object(t.moves[31], "TransferLadder") == target);
    CHECK(w.get_bool(t.moves[31], "bFitForGrab"));
    t.play(32, {}, 22);
    CHECK_EQ(w.get_byte(t.pawn, "OldMovementState"), 31);
    CHECK(w.get_object(t.moves[22], "Ladder") == target);
    t.play(24, {}, 21);
    t.play(30);
    t.mounted(target);
    t.check_rung(t.moves[22], last_grip(w, target));
    t.check_contact("TdTutorialCheckpoint_127");
}

void exit_to_roof(LadderRun& t) {
    t.play(3, stick(128, MeL1, 0));
    CHECK_EQ(t.state(), 31);
    CHECK_EQ(t.w.get_byte(t.moves[31], "TransferMove"), 14);
    CHECK(!t.w.get_object(t.moves[31], "TransferLadder"));
    t.play(40, {}, 3);
    t.play(20);
    t.play(30, stick(0), 10);
    t.play(80, {}, 1);
    // The following tutorial instruction can acquire its own input lock
    // half a second after landing. Check the climb release before it starts.
    t.play(12);
    t.released();
    t.play(3);
    t.check_contact("TdTutorialCheckpoint_17");
}
}  // namespace

TEST(me_ladder_sp00_pipe_chain) {
    at_both_rates([](LadderRun& t) {
        auto& w = t.w;
        auto* pipe = t.actor("TdLadderVolume_5");
        auto* next = t.actor("TdLadderVolume_4");
        CHECK(!w.get_bool(pipe, "bCanExitAtTop") && !w.get_bool(next, "bCanExitAtTop"));
        const auto last = last_grip(w, pipe);
        t.start(pipe, 260, t.hz == 30 ? -22 : 30, w.get_vec(pipe, "Start").z + 2*t.body.z, 0, true);
        t.play(4);
        t.play(40, stick(0), 22);
        CHECK(w.get_object(t.moves[22], "Ladder") == pipe && w.get_object(t.moves[21], "Ladder") == pipe);
        CHECK(!w.get_bool(t.pawn, "bCollideWorld"));
        t.play(20, {}, 21);
        t.play(20);
        t.mounted(pipe);
        CHECK(!w.get_bool(t.pawn, "bClimbLeftHand"));
        t.check_pipe_pose();
        const float initial = t.pos().z;
        // The short pipe is out of reach from the bottom of the long one.
        t.play(3, stick(128, MeL1, 0));
        t.play(15);
        CHECK_EQ(t.state(), 21);
        CHECK(!w.get_object(t.moves[31], "TransferLadder"));
        t.play(6, stick(0));
        CHECK(t.pos().z > initial && t.pos().z < last.z);
        t.play(140, stick(0));
        t.mounted(pipe);
        CHECK(w.get_bool(t.pawn, "bClimbLeftHand"));
        t.check_pipe_pose();
        t.check_rung(t.moves[21], last);
        t.check_contact("TdTutorialCheckpoint_89");
        transfer_to_pipe(t, next, false);
        exit_to_roof(t);
        std::printf("SP00 pipes %d Hz, climb %.1f, 5 -> 4 -> roof, walking\n", t.hz, last.z - initial);
    });
}

TEST(me_ladder_sp00_timed_pipe_chain) {
    // Replay uninterrupted pad inputs. Neither transfer waits for a move
    // change, a checkpoint or a particular position before pressing L1.
    for (int lead : {0, 3}) {
        at_both_rates([lead](LadderRun& t) {
            auto* pipe = t.actor("TdLadderVolume_5");
            t.start(pipe, lead ? 245 : 260, lead ? 40 : 0, t.w.get_vec(pipe, "Start").z + 2*t.body.z,
                    lead ? -900 : 0, true);
            const auto left_jump = [&] {
                t.play(lead, stick(128, 0, 0));
                t.play(3, stick(128, MeL1, 0));
                CHECK_EQ(t.state(), 31);
            };
            t.play(4);
            t.play(172 + lead, stick(0));
            t.play(12);
            CHECK_EQ(t.state(), 21);
            t.check_contact("TdTutorialCheckpoint_89");
            left_jump();
            t.play(48 + lead);
            CHECK_EQ(t.state(), 21);
            t.check_contact("TdTutorialCheckpoint_127");
            left_jump();
            t.play(50 + lead);
            CHECK_EQ(t.state(), 3);
            t.play(20, stick(0));
            t.play(65);
            t.released();
            t.check_contact("TdTutorialCheckpoint_17");
        });
    }
}

TEST(me_ladder_sp00_air_catch_look_transfer_and_release) {
    at_both_rates([](LadderRun& t) {
        auto& w = t.w;
        auto* pipe = t.actor("TdLadderVolume_5");
        const auto last = last_grip(w, pipe);
        const float distance = actor_shape(w, pipe).half_extent.y + t.body.x + 8;
        // Start level with the last grip and outside the brush. The fall
        // must leave room to climb even with strong lateral air control.
        t.start(pipe, distance, t.hz == 30 ? 11 : -15, last.z, t.hz == 30 ? 600 : -400, false);
        t.play(10, stick(0), 2);
        t.play(30, stick(0), 22);
        CHECK_EQ(w.get_byte(t.pawn, "OldMovementState"), 2);
        CHECK(w.get_bool(t.moves[22], "bPlayingImpact"));
        CHECK(w.get_name(t.moves[22], "CurrentCustomAnimName") == names().make("PipeClimbHangStart"));
        t.play(22, {}, 21);
        t.play(40);
        t.mounted(pipe);
        CHECK(t.pos().z < last.z);
        t.play(50, stick(0));
        t.play(14);
        t.check_rung(t.moves[21], last);
        transfer_to_pipe(t, t.actor("TdLadderVolume_4"), true);
        const float z = t.pos().z;
        t.play(2, stick(128, MeL2));
        CHECK_EQ(t.state(), 2);
        t.play(55);
        CHECK(t.pos().z < z - t.body.z);
        t.released();
    });
}

TEST(me_ladder_sp00_direct_pipe_to_ledge) {
    at_both_rates([](LadderRun& t) {
        auto* pipe = t.actor("TdLadderVolume_4");
        const auto last = last_grip(t.w, pipe);
        const float distance = actor_shape(t.w, pipe).half_extent.y + t.body.x + 4;
        t.start(pipe, distance, t.hz == 30 ? 18 : -20, last.z + 140, 0, false);
        t.play(36, stick(0), 21);
        t.play(40);
        t.mounted(pipe);
        check_position(t.pos(), last);
        // No previous GrabTransfer to supply a stale MoveLedgeLocation.
        exit_to_roof(t);
    });
}

TEST(me_ladder_sp00_turn_and_jump_off) {
    at_both_rates([](LadderRun& t) {
        auto& w = t.w;
        auto* pipe = t.actor("TdLadderVolume_5");
        const auto top = last_grip(w, pipe);
        const float distance = actor_shape(w, pipe).half_extent.y + t.body.x + 8;
        t.start(pipe, distance, t.hz == 30 ? -8 : 19, top.z, -200, false);
        t.play(45, stick(0), 21);
        t.play(36);
        t.mounted(pipe);
        const auto hold = t.pos();
        CHECK(hold.z < top.z);
        t.play(2, stick(128, MeR1));
        t.play(14);
        const auto yaw = w.get_rot(t.pc, "Rotation").yaw - w.get_rot(t.pawn, "Rotation").yaw;
        CHECK(std::abs(int16_t(yaw)) > 16384);
        t.check_climb_pose(6, "LadderClimbLookLeft", "HangTurnLeftIdle");
        // GetAimMode prevents a new step when looking back over a shoulder.
        t.play(8, stick(0));
        check_position(t.pos(), hold);
        t.play(2, stick(128, MeL1));
        CHECK_EQ(t.state(), 13);
        t.play(10);
        const auto n = w.get_vec(pipe, "WallNormal"), p = t.pos();
        CHECK((p.x - hold.x)*n.x + (p.y - hold.y)*n.y > t.body.x && p.z > hold.z);
        CHECK(!w.get_object(t.moves[21], "Ladder"));
        check_position(actor_shape(w, t.pawn).half_extent, t.body);
        CHECK(w.get_bool(t.pawn, "bCollideWorld") && w.get_byte(t.pawn, "Physics") == PHYS_Falling);
    });
}

TEST(me_ladder_sp00_hard_catch_and_slide_to_ground) {
    at_both_rates([](LadderRun& t) {
        auto& w = t.w;
        auto* pipe = t.actor("TdLadderVolume_5");
        const float distance = actor_shape(w, pipe).half_extent.y + t.body.x + 8;
        t.start(pipe, distance, -18, last_grip(w, pipe).z + 192, -800, false);
        // Build downward speed before steering into the pipe. A longer
        // horizontal approach alone depends on the pawn's air control.
        t.play(10);
        CHECK_EQ(t.state(), 2);
        // The centre must enter before touching the deck. IntoClimb
        // already aligns velocity in the tick that begins the mount.
        float incoming = 0.f;
        for (int i = 0; i < 44 && t.state() != 22; ++i) {
            incoming = w.get_vec(t.pawn, "Velocity").z;
            t.play(1, stick(0));
        }
        CHECK_EQ(t.state(), 22);
        CHECK(incoming < -800.f);
        CHECK(w.get_name(t.moves[22], "CurrentCustomAnimName") == names().make("PipeClimbHangStartHard"));
        t.play(25, {}, 21);
        t.play(40);
        t.mounted(pipe);
        const auto hold = t.pos();
        // Look over the other shoulder, then face the pipe again before sliding.
        t.play(20, stick(128, 0, 128, 255));
        t.play(10);
        t.check_climb_pose(7, "LadderClimbLookRight", "HangTurnRightIdle");
        t.play(20, stick(128, 0, 128, 0));
        t.play(10);
        t.check_pipe_pose();
        t.play(8, stick(255));
        CHECK(w.get_bool(t.pawn, "bClimbDownFast"));
        t.check_climb_pose(5, "PipeClimbDownFast");
        t.play(64, stick(255), 1);
        t.play(15);
        t.released();
        CHECK(t.pos().z < hold.z - t.body.z);
    });
}

TEST(me_ladder_sp00_ladder_top_and_descent) {
    at_both_rates([](LadderRun& t) {
        auto& w = t.w;
        auto* ladder = t.actor("TdLadderVolume_0");
        const auto top = last_grip(w, ladder);
        CHECK(w.get_bool(ladder, "bCanExitAtTop"));
        t.start(ladder, -190, t.hz == 30 ? -16 : 15, w.get_vec(ladder, "End").z + 140, 32768, true);
        t.play(5);
        const float deck = t.pos().z;  // After normal floor correction on the sloping approach.
        t.play(38, stick(0), 22);
        t.play(12);
        CHECK(w.get_name(t.moves[22], "CurrentCustomAnimName") == names().make("LadderEnterTop"));
        CHECK(w.get_bool(t.pawn, "bIsUsingRootMotion") && w.get_bool(t.pawn, "bIsUsingRootRotation"));
        t.play(65, {}, 21);
        t.play(16);
        t.mounted(ladder);
        t.check_climb_pose(0, "LadderClimbUpLeftHandStill");
        const float initial = t.pos().z;
        CHECK(initial < top.z);
        // Partial deflection plays the ascent clip backwards, one rung at a time.
        t.play(6, stick(239));
        CHECK(!w.get_bool(t.pawn, "bClimbDownFast"));
        auto* node = w.get_object(t.moves[21], "CurrentCustomAnimNode");
        CHECK(node && w.get_bool(node, "bPlaying") && w.get_float(node, "Rate") < 0);
        const float anim_time = w.get_float(node, "CurrentTime");
        t.play(1, stick(239));
        CHECK(w.get_float(node, "CurrentTime") < anim_time);
        t.play(20);
        t.check_climb_pose(1, "LadderClimbUpRightHandStill");
        const float slow = t.pos().z;
        const int from = query<int>(w, ladder, "GetClosestStep", initial);
        const int to = query<int>(w, ladder, "GetClosestStep", slow);
        CHECK_EQ(from - to, 1);
        t.check_rung(t.moves[21], query<Vec3>(w, ladder, "GetLadderLocation", to));
        t.play(14, stick(255));
        CHECK(w.get_bool(t.pawn, "bClimbDownFast") && w.get_byte(t.pc, "bIgnoreLookInput"));
        t.check_climb_pose(2, "LadderClimbDownFast");
        CHECK(w.get_vec(t.pawn, "Velocity").z < -100);
        t.play(30);
        CHECK(!w.get_bool(t.pawn, "bClimbDownFast") && !w.get_byte(t.pc, "bIgnoreLookInput"));
        t.mounted(ladder);
        const float fast = t.pos().z;
        CHECK(fast < slow - w.get_float(ladder, "StepHeight"));
        const int grip = query<int>(w, ladder, "GetClosestStep", fast);
        t.check_rung(t.moves[21], query<Vec3>(w, ladder, "GetLadderLocation", grip));
        for (int i = 0; i < 120 && !w.get_bool(t.pawn, "bIsUsingRootMotion"); ++i) t.play(1, stick(0));
        CHECK(w.get_bool(t.pawn, "bIsUsingRootMotion") && !w.get_bool(t.pawn, "bCollideWorld"));
        t.play(60, stick(0), 1);
        t.play(20);
        t.released();
        // StaticMeshActor_882 at (-4144.08,-1369.11,4080). The initial
        // stationary placement reuses its base (012BFAC7). On return the
        // moving cylinder (TdGame #6555) takes the fresh 00DBB07D contact
        // and the 012BFD2E correction.
        CHECK_NEAR(deck, 4080.f + 90.f, .1f);
        CHECK_NEAR(t.pos().z, deck + 1.f + 2.15f, .1f);
        std::printf("SP00 ladder %d Hz, top entry %.1f, slow %.1f, fast %.1f, deck %.1f\n",
                    t.hz, initial, slow, fast, t.pos().z);
    });
}

TEST(me_ladder_sp00_neutral_contact_release_and_reentry) {
    at_both_rates([](LadderRun& t) {
        auto& w = t.w;
        auto* pipe = t.actor("TdLadderVolume_5");
        // The brush extends 64 units from the pipe. A cylinder grazing
        // the brush with its centre outside does not enter the volume.
        const float z = w.get_vec(pipe, "Start").z + 150;
        t.start(pipe, 88, 13, z, 0, true);
        t.play(2);
        CHECK_EQ(t.state(), 1);
        CHECK(!w.get_object(t.pawn, "ActiveMovementVolume"));
        CHECK(w.get_object(t.pawn, "PhysicsVolume") != pipe);
        t.start(pipe, 55, 13, z, 0, true);
        t.play(18);
        CHECK_EQ(t.state(), 1);
        CHECK(w.get_object(t.pawn, "PhysicsVolume") == pipe);
        CHECK(w.get_object(t.pawn, "ActiveMovementVolume") == pipe);
        CHECK(!w.get_object(t.moves[22], "Ladder") && !w.get_object(t.moves[21], "Ladder"));
        t.play(5, stick(255));
        t.play(16);
        CHECK_EQ(t.state(), 1);
        CHECK(!w.get_object(t.pawn, "ActiveMovementVolume"));
        t.play(40, stick(0), 21);
        t.play(24);
        t.play(2, stick(128, MeL2));
        t.play(14);
        t.play(36, stick(0));
        // A release inside the brush must not reattach the pawn on every tick.
        t.released();
        t.play(26, stick(255));
        t.play(55, stick(0), 21);
        t.play(24);
        t.mounted(pipe);
    });
}

TEST(me_ladder_sp00_reject_wrong_facing) {
    at_both_rates([](LadderRun& t) {
        auto* pipe = t.actor("TdLadderVolume_5");
        t.start(pipe, 55, 12, t.w.get_vec(pipe, "Start").z + 350, 32768, false);
        t.play(12);  // Sample the rejection while still above the floor.
        CHECK_EQ(t.state(), 2);
        CHECK(t.w.get_object(t.pawn, "PhysicsVolume") == pipe);
        CHECK(t.w.get_object(t.pawn, "ActiveMovementVolume") == pipe);
        t.play(10, stick(0));
        t.play(24);
        t.released();
    });
}

TEST(me_ladder_sp00_reject_missed_brush) {
    at_both_rates([](LadderRun& t) {
        auto* pipe = t.actor("TdLadderVolume_5");
        const float side = actor_shape(t.w, pipe).half_extent.x + t.body.x + 16;
        t.start(pipe, 172, side, t.w.get_vec(pipe, "Start").z + 190, 0, true);
        t.play(46, stick(0));
        t.play(16);
        t.released();
        CHECK(!t.w.get_object(t.pawn, "ActiveMovementVolume"));
    });
}
