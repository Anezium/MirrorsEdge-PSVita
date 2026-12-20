// Real SP00 inputs, authored animation nodes and (when supplied) both Vita
// draw meshes. ME_CHARACTER_DIR points to the staged characters directory.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <vector>

#include "core/actor_collision.h"
#include "core/animtree.h"
#include "core/me_runtime.h"
#include "core/me_world.h"
#include "core/ue_math.h"
#include "test.h"
#include "vita/me_characters.h"

using namespace amr;

namespace {
struct SlideReplay {
    MeWorld& session;
    World& w;
    MeHud& hud;
    Object* pawn;
    int hz;
    int frame = 0;
    Object* slot = nullptr;
    AnimTreeRuntime* tree = nullptr;
    vita::MeCharacters cast;
    std::vector<vita::AliceDrawVertex> upper, lower, npc;
    float max_eye_error = 0.f, max_recovery_step = 0.f;
    int samples = 0, bind_hands = 0, max_torso = 0;

    int move() const { return w.get_byte(pawn, "MovementState"); }
    void hold(int count, uint32_t buttons = 0, int ly = 128) {
        PadSample pad;
        pad.dt = 1.f / hz;
        pad.buttons = buttons;
        pad.ly = ly;
        for (int i = 0; i < count; ++i) {
            hud.tick((frame + 1) * 1000 / hz - frame * 1000 / hz);
            ++frame;
            if (!session.tick_pad(pad)) throw std::runtime_error("SP00 pad tick failed");
        }
    }

    void start() {
        for (int i = 0; i < 20 * hz && hud.state().prompt.find("[L]") == std::string::npos; ++i)
            hold(1);
        hold(hz / 2);
        hold(hz / 5, MeL1);
        hold(2 * hz + 4);
        slot = w.get_object(pawn, "CustomFullBodyNode1p");
        tree = slot ? animtree_runtime_for_object(w, slot) : nullptr;
        if (!tree || !tree->valid()) throw std::runtime_error("missing SP00 player tree");
        if (const char* dir = std::getenv("ME_CHARACTER_DIR")) {
            std::string why;
            if (!cast.load(w, dir, why)) throw std::runtime_error(why);
            upper.resize(cast.upper.vertices.size());
            lower.resize(cast.parts[0].vertices.size());
            npc.resize(cast.npcs[0].vertices.size());
        }
        const float standing = eye();
        hold(hz / 2, MeL2);
        CHECK_EQ(move(), 15);
        CHECK(eye() < standing - 40.f);
        advancing("CrouchStill", MeL2, 128);
        hold(1);
        auto* camera = w.get_object(pawn, "CustomCameraNode");
        CHECK(tree->played_animation(camera) == names().make("CrouchIntoStand"));
        hold(hz / 2);
        CHECK_NEAR(eye(), standing, 3.f);
        CHECK(session.press_hud(MeHudKey::Select) == MeHudAction::Objectives);
        CHECK(session.press_hud(MeHudKey::Select) == MeHudAction::Resume);
        hold(hz / 2);
    }

    // A cooked node can already have a nonzero editor time while inactive.
    // Require its clock to advance under a real pad tick.
    void advancing(const char* clip, uint32_t buttons, int ly) {
        for (auto* node : tree->nodes()) {
            if (w.get_name(node, "AnimSeqName") != names().make(clip)) continue;
            const float before = w.get_float(node, "CurrentTime");
            hold(1, buttons, ly);
            CHECK(w.get_float(node, "CurrentTime") != before);
            return;
        }
        throw std::runtime_error(std::string("missing node for ") + clip);
    }

    float eye(bool expect_limbs = false) {
        PlayerCameraPOV view;
        std::string why;
        if (!session.player_view(view, why)) throw std::runtime_error(why);
        ++samples;
        Vec3 joint{};
        if (!tree->bone_transform(names().make("EyeJoint"), 0, &joint, nullptr))
            throw std::runtime_error("missing EyeJoint");
        const float dx = joint.x - view.location.x, dy = joint.y - view.location.y;
        const float dz = joint.z - view.location.z;
        const float error = std::sqrt(dx*dx + dy*dy + dz*dz);
        if (!std::isfinite(error)) throw std::runtime_error("invalid SP00 camera");
        max_eye_error = std::max(max_eye_error, error);
        for (const char* hand : {"LeftHand", "RightHand"}) {
            const auto& bones = tree->mesh()->bones;
            const auto b = std::find_if(bones.begin(), bones.end(), [&](const auto& v) { return v.name == hand; });
            if (b == bones.end()) throw std::runtime_error("missing player hand");
            Quat q{};
            if (!tree->bone_transform(names().make(hand), 2, nullptr, &q))
                throw std::runtime_error("missing hand transform");
            const auto& r = b->ref.rot;
            if (!(std::abs(q.x*r.x + q.y*r.y + q.z*r.z + q.w*r.w) < .99999f)) ++bind_hands;
        }
        if (!upper.empty()) {
            if (!cast.capture(w) || !cast.first_person_visible() || !cast.skin(upper.data(), lower.data(), npc.data()))
                throw std::runtime_error("missing first-person draw meshes");
            const int arms = in_view(cast.upper, upper, view);
            const int legs = in_view(cast.parts[0], lower, view);
            if (expect_limbs) CHECK(arms > 0 && legs > 0);
        }
        return view.location.z;
    }

    int in_view(const vita::AliceMesh& mesh, const std::vector<vita::AliceDrawVertex>& vertices,
                const PlayerCameraPOV& view) {
        float forward[3], right[3], up[3];
        rot_axes(view.rotation.pitch, view.rotation.yaw, view.rotation.roll, forward, right, up);
        const float tangent = std::tan(view.fov * .008726646f);
        int count = 0, torso = 0;
        for (size_t i = 0; i < vertices.size(); ++i) {
            const auto& v = vertices[i];
            auto dot = [&](const float* axis) {
                return (v.x - view.location.x)*axis[0] + (v.y - view.location.y)*axis[1] +
                       (v.z - view.location.z)*axis[2];
            };
            const float depth = dot(forward);
            if (depth < session.near_clip() || std::abs(dot(right)) >= depth*tangent ||
                std::abs(dot(up)) >= depth*tangent*544.f/960.f) continue;
            ++count;
            const auto& vertex = mesh.vertices[i];
            const int j = int(std::max_element(vertex.weight, vertex.weight + 4) - vertex.weight);
            const auto& bone = mesh.bones[vertex.bone[j]].name;
            if (bone == "Hips" || bone.find("Spine") == 0) ++torso;
        }
        max_torso = std::max(max_torso, torso);
        return count;
    }

    void slide(int duration, bool continue_run, bool recrouch = false, int abort_frame = 0) {
        hold(hz, 0, 0);
        advancing("RunFwd", 0, 0);
        const float standing = eye();
        // 011F8640 compares speed against Default__TdMove_Slide.SlideAbortSpeed
        // (250) every pre tick. TdGame export 14682 immediately sets Crouch.
        // Sample the last frame before the move changes, then
        // keep the button down for the full two-second input.
        const int sample = abort_frame ? abort_frame - 1 : duration;
        for (int i = 0; i < sample; ++i) {
            hold(1, MeL2, 0);
            if (abort_frame && i + 1 == sample - 1)
                CHECK(w.get_vec(pawn, "Velocity").x >= 250.f);
            if (i + 1 < sample) eye();
        }
        CHECK_EQ(move(), 16);
        auto* entry = tree->custom_sequence(slot);
        if (!entry || w.get_name(entry, "AnimSeqName") != names().make("CrouchSlide"))
            throw std::runtime_error("missing slide entry");
        const bool long_hold = sample > hz * tree->playback_length(entry);
        if (abort_frame) CHECK(!long_hold);
        else if (duration == 2*hz) CHECK(long_hold);
        if (long_hold) {
            CHECK(!w.get_bool(slot, "bIsPlayingCustomAnim"));
            CHECK(!w.get_bool(entry, "bPlaying"));
            advancing("CrouchSlideEnd", MeL2, 0);
        }
        float last = eye(duration >= hz / 2);
        if (duration >= hz / 2) CHECK(last < standing - 70.f);

        // A release during entry is latched until the move timer fires. A
        // second press before it fires keeps the pawn crouched on exit.
        const int ly = continue_run ? 0 : 128;
        auto recover = [&](uint32_t buttons) {
            hold(1, buttons, ly);
            const float now = eye();
            max_recovery_step = std::max(max_recovery_step, std::abs(now - last));
            last = now;
        };
        if (abort_frame) {
            CHECK_EQ(move(), 16);
            CHECK(w.get_vec(pawn, "Velocity").x < 250.f);
            recover(MeL2);
            CHECK_EQ(move(), 15);
        }
        for (int i = 0; i < hz && move() == 16; ++i) {
            recover(i && recrouch ? MeL2 : 0);
        }
        auto* exit = tree->custom_sequence(slot);
        if (!exit || w.get_name(exit, "AnimSeqName") != names().make("CrouchSlideToCrouch"))
            throw std::runtime_error("missing slide recovery");
        if (!long_hold) {
            CHECK(entry != exit);
            CHECK(w.get_name(entry, "AnimSeqName") == names().make("CrouchSlide"));
            CHECK(w.get_bool(entry, "bPlaying"));
            CHECK(!w.get_bool(entry, "bCauseActorAnimEnd"));
        }
        CHECK(w.get_bool(slot, "bIsPlayingCustomAnim"));
        CHECK_NEAR(w.get_float(exit, "CurrentTime"), 1.f / hz, .001f);
        // The timer can set Crouch after this frame's PlayerMove. The
        // next PlayerMove consumes the released button without restarting
        // the recovery sequence.
        if (abort_frame) {
            for (int i = abort_frame; i < duration; ++i) {
                recover(MeL2);
                CHECK_EQ(move(), 15);
            }
            recover(0);
        } else if (!recrouch && move() == 15) {
            recover(0);
            CHECK_NEAR(w.get_float(exit, "CurrentTime"), 2.f / hz, .001f);
        }
        CHECK_EQ(move(), recrouch ? 15 : 1);
        for (int i = 0; i < hz; ++i) recover(recrouch ? MeL2 : 0);
        CHECK(!w.get_bool(slot, "bIsPlayingCustomAnim"));
        CHECK(!w.get_bool(exit, "bPlaying"));
        CHECK_NEAR(w.get_float(exit, "CurrentTime"), tree->playback_length(exit), .001f);
        if (recrouch) {
            CHECK_EQ(move(), 15);
            CHECK(last < standing - 35.f);
            advancing("CrouchStill", MeL2, 128);
            hold(hz / 2, MeL2, 0);
            advancing("CrouchFwd", MeL2, 0);
            hold(hz, MeL2, 255);
            CHECK_EQ(move(), 15);
            advancing("CrouchBwd", MeL2, 255);
        } else {
            CHECK_NEAR(last, standing, 10.f);
        }
        hold(hz);
        CHECK_EQ(move(), 1);
        advancing("Stand", 0, 128);
    }
};

void replay(int hz, bool reduced_braking = false) {
    const char* data = std::getenv("ME_SIM_PERF_PACK");
    const char* alc = std::getenv("ME_SIM_PERF_ALC");
    if (!data && !alc) return;
    if (!data || !alc) throw std::runtime_error("SP00 requires ME_SIM_PERF_PACK and ME_SIM_PERF_ALC");
    MeRuntime runtime;
    if (!runtime.boot(data, "FRA", [](const auto&) {}, MeRuntime::Use::PrepareWorld))
        throw std::runtime_error("SP00 boot failed");
    MeWorld session(runtime);
    std::string why;
    if (!session.prepare(alc, why)) throw std::runtime_error(why);
    auto& w = session.world;
    w.configure_touch_broadphase(TouchBroadphaseMode::On);
    auto& hud = session.enable_hud(MeHudLanguage::FRA);
    const auto game = session.start();
    if (!game.error.empty() || !game.pawn) throw std::runtime_error("SP00 start " + game.error);
    SlideReplay r{session, w, hud, game.pawn, hz};
    r.start();
    if (reduced_braking) {
        // Exercise the full entry and loop on the same flat roof. With normal braking,
        // 011F8640 aborts on flat ground before the 1.5 s entry finishes.
        w.set_float(game.pawn, "BrakingFrictionStrength", .25f);
        r.slide(2*hz, false);
    } else if (hz == 30) {
        r.slide(29, true);    // Owner log frames 3947 to 3976.
        r.slide(2*hz, false, false, 35);
    } else {
        r.slide(hz / 10, false);
        r.slide(hz / 4, false, true);
    }
    std::printf("    SP00 %d Hz samples=%d peak eye error=%.3f rise/fall step=%.2f bind hands=%d "
                "mesh=%d peak torso vertices=%d\n", hz, r.samples, r.max_eye_error, r.max_recovery_step,
                r.bind_hands, int(!r.upper.empty()), r.max_torso);
    CHECK(r.max_eye_error < .1f);
    CHECK(r.max_recovery_step < 20.f);
    CHECK_EQ(r.bind_hands, 0);
    CHECK_EQ(r.max_torso, 0);
    CHECK(w.event_errors().empty());
    CHECK(w.vm().missing_natives().empty());
}
}  // namespace

TEST(me_slide_pose_sp00_30hz) { replay(30); }
TEST(me_slide_pose_sp00_full_entry) { replay(30, true); }
TEST(me_slide_pose_sp00_60hz) { replay(60); }
