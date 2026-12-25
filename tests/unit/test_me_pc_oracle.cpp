// Replays the recorder tapes and compares every tick with what the retail PC
// game did (tests/golden/pc_oracle, see tools/pc_oracle/README.md). A failure
// here means the movement changed away from the PC game. Only a new PC
// recording justifies a change to the expected values.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "../../tools/pc_oracle/tape_replay.h"
#include "core/me_runtime.h"
#include "test.h"

using namespace amr;

namespace {
// The gaps left today are 0.25 units and 0.39 units/s. They come from contact
// distances on edges, not from a different speed or path.
constexpr float kDistance = .3f;
constexpr float kSpeed = .5f;
// Held against a step too high to climb, the PC pawn bounces back .21 units on
// one tick and shows 6.3 units/s where ours stays still.
constexpr float kPushSpeed = 7.f;
// The turn on a bar adds the rotation of its clip tick by tick. At the end of the clip ours is 33 of 65536 away, 0.18
// degrees, and exact again when the clip has left.
constexpr int kYaw = 40;

// Ticks where the place itself makes a gap larger. "to" is included.
struct WiderGap {
    std::string label;
    int from, to;
    float distance, speed;
};

struct PcTick {
    Vec3 loc, vel;
    int physics = 0, move_state = 0;
    int yaw = 0;  // only in the trace of a turn
    bool has_yaw = false;
    int view = 0;  // only in the trace of a look
    bool has_view = false;
};
using PcTrace = std::map<std::pair<std::string, int>, PcTick>;

PcTrace read_pc_trace(const std::string& path) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("cannot read " + path);
    PcTrace trace;
    std::string line;
    std::getline(in, line);  // column names
    while (std::getline(in, line)) {
        for (char& c : line) if (c == ',') c = ' ';
        std::istringstream text(line);
        std::string label;
        int tick = 0;
        PcTick t;
        if (text >> label >> tick >> t.loc.x >> t.loc.y >> t.loc.z >> t.vel.x >> t.vel.y >> t.vel.z >> t.physics >> t.move_state) {
            t.has_yaw = bool(text >> t.yaw);
            t.has_view = bool(text >> t.view);
            trace[{label, tick}] = t;
        }
    }
    return trace;
}

float gap(const Vec3& a, const Vec3& b) {
    return std::max({std::fabs(a.x - b.x), std::fabs(a.y - b.y), std::fabs(a.z - b.z)});
}

void compare_with_pc(const std::string& tape, const std::set<std::string>& pushing = {},
                     const std::vector<WiderGap>& wider = {}) {
    const char *data = std::getenv("ME_SP00_DATA"), *alc = std::getenv("ME_SP00_ALC");
    if (!data || !alc) {
        std::printf("SKIP: needs ME_SP00_DATA and ME_SP00_ALC\n");
        return;
    }
    const std::string root = AMR_SOURCE_DIR;
    const auto pc = read_pc_trace(root + "/tests/golden/pc_oracle/" + tape + ".csv");
    CHECK(!pc.empty());

    MeRuntime runtime;
    if (!runtime.boot(data, "FRA", [](const auto&) {}, MeRuntime::Use::PrepareWorld)) throw std::runtime_error("SP00 boot failed");
    MeWorld session(runtime);
    std::string why;
    if (!session.prepare(alc, why)) throw std::runtime_error(why);
    session.world.configure_touch_broadphase(TouchBroadphaseMode::On);
    TapeReplay replay{session, session.world};
    if (!replay.game.error.empty() || !replay.game.pawn) throw std::runtime_error("SP00 startup " + replay.game.error);

    size_t compared = 0;
    float distance = 0, speed = 0;
    int angle = 0;
    std::map<std::string, bool> diverged;
    replay.sample = [&](const char* label, int index, float, float, Vec3) {
        const auto found = pc.find({label, index});
        if (diverged[label]) return;
        const Vec3 loc = replay.vec("Location"), vel = replay.vec("Velocity");
        const int physics = session.world.get_byte(replay.game.pawn, "Physics");
        const int state = session.world.get_byte(replay.game.pawn, "MovementState");
        const int yaw = session.world.get_rot(replay.game.pawn, "Rotation").yaw;
        int turned = found != pc.end() && found->second.has_yaw ? std::abs(int(int16_t(yaw - found->second.yaw))) : 0;
        if (found != pc.end() && found->second.has_view)
            turned = std::max(turned, std::abs(int(int16_t(session.world.get_rot(replay.game.player_controller, "Rotation").yaw - found->second.view))));
        float allowed = pushing.count(label) ? kPushSpeed : kSpeed, reach = kDistance;
        for (const auto& w : wider) if (w.label == label && index >= w.from && index <= w.to) { reach = w.distance; allowed = w.speed; }
        const bool same = found != pc.end() && gap(loc, found->second.loc) <= reach && gap(vel, found->second.vel) <= allowed &&
            physics == found->second.physics && state == found->second.move_state &&
            turned <= kYaw;
        CHECK(same);
        ++compared;
        if (same) {
            distance = std::max(distance, gap(loc, found->second.loc));
            speed = std::max(speed, gap(vel, found->second.vel));
            angle = std::max(angle, turned);
            return;
        }
        diverged[label] = true;  // later ticks only repeat the first divergence
        if (found == pc.end()) return void(std::printf("%s %s: the PC segment ended before tick %d\n", tape.c_str(), label, index));
        const PcTick& t = found->second;
        std::printf("%s %s tick %d\n  PC   (%.3f %.3f %.3f) velocity (%.2f %.2f %.2f) physics %d move %d yaw %d\n"
                    "  ours (%.3f %.3f %.3f) velocity (%.2f %.2f %.2f) physics %d move %d yaw %d\n", tape.c_str(), label, index,
                    double(t.loc.x), double(t.loc.y), double(t.loc.z), double(t.vel.x), double(t.vel.y), double(t.vel.z), t.physics, t.move_state, t.yaw,
                    double(loc.x), double(loc.y), double(loc.z), double(vel.x), double(vel.y), double(vel.z), physics, state, yaw);
    };
    for (const auto& step : read_tape(root + "/tools/pc_oracle/tapes/" + tape + ".tape")) replay.run(step);
    bool any = false;
    for (const auto& [label, bad] : diverged) any |= bad;
    if (!any) CHECK_EQ(compared, pc.size());
    std::printf("%s: %zu of %zu PC ticks, largest gap %.3f units, %.3f units/s, yaw %d\n", tape.c_str(), compared, pc.size(),
                double(distance), double(speed), angle);
}
}  // namespace

TEST(me_pc_oracle_sp00_rest_starts) { compare_with_pc("sp00_rest_starts"); }
TEST(me_pc_oracle_sp00_stairs) { compare_with_pc("sp00_stairs"); }
TEST(me_pc_oracle_sp00_natural) { compare_with_pc("sp00_natural"); }
TEST(me_pc_oracle_sp00_buttons) { compare_with_pc("sp00_buttons"); }
// At 30 Hz the PC loses the speed of this vault: 463 forward becomes .09. Without the step of the console, so do we.
TEST(me_pc_oracle_sp00_rail_flat) {
    // Three places where a small gap grows. On tick 20 she rests on the end of the planks, a face that drops 10.9 units
    // per unit of way, so .07 become .79 in height and the vault starts from there. On tick 13 the jump reaches a fixed
    // height from a start .017 higher, half a unit per second. On tick 31 she lands on the edge of a box.
    compare_with_pc("sp00_rail_flat", {}, {{"flat_vault", 20, 29, .8f, 4.5f}, {"jump_vault", 13, 13, kDistance, .52f},
                                           {"jump_vault", 31, 33, 1.1f, 33.f}});
}
TEST(me_pc_oracle_sp00_box_natural) { compare_with_pc("sp00_box_natural", {"step42_rest", "low25_rest"}); }
TEST(me_pc_oracle_sp00_bar_turn) { compare_with_pc("sp00_bar_turn"); }
TEST(me_pc_oracle_sp00_air_turn_look) { compare_with_pc("sp00_air_turn_look"); }
