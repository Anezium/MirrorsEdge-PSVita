// The recorder's trace, produced by our engine on the host. These rows are
// never PC data. Usage: pc_oracle_host_trace <out.csv>
//   [--start forward|reverse|offcentre x y z]...   replace a computed anchor
// Needs ME_SP00_DATA and ME_SP00_ALC, like tests/unit/test_me_walking_collision.cpp,
// whose start() and tick() this follows.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>

#include "core/me_runtime.h"
#include "core/me_sp01.h"
#include "core/me_world.h"
#include "core/movement.h"
#include "core/natives_engine.h"
#include "core/player.h"

using namespace amr;

namespace {
struct Start { bool set = false; Vec3 at{}; };

struct Recorder {
    MeWorld& session;
    World& w;
    GameStartup game;
    FILE* out;
    unsigned frame = 0;
    static constexpr float dt = 1.f / 30;

    Vec3 vec(const char* name) { return w.get_vec(game.pawn, name); }

    void tick(const char* label, int index, int ly) {
        PadSample pad{};
        pad.dt = dt;
        pad.lx = 128;
        pad.ly = ly;
        const Vec3 pre = vec("Location");
        if (!session.tick_pad(pad)) throw std::runtime_error("SP00 replay paused");
        ++frame;
        if (!label) return;
        const Vec3 l = vec("Location"), v = vec("Velocity"), a = vec("Acceleration");
        const auto& info = pawn_movement_info(game.pawn);
        const Rot3 r = w.get_rot(game.pawn, "Rotation"), view = w.get_rot(game.player_controller, "Rotation");
        Object* base = w.get_object(game.pawn, "Base");
        std::fprintf(out, "%s,%d,%u,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%d,%d,%d,%d,%d,%d,%.9g,%.9g,%.9g,%s,%.9g,0,%.9g,"
                          ",,,,,%.9g,%.9g,%.9g,%.9g,,\n",
                     label, index, frame, double(dt), double(l.x), double(l.y), double(l.z), double(v.x), double(v.y), double(v.z),
                     double(a.x), double(a.y), double(a.z), r.pitch, r.yaw, r.roll, view.yaw,
                     w.get_byte(game.pawn, "Physics"), w.get_byte(game.pawn, "MovementState"),
                     double(info.floor_normal.x), double(info.floor_normal.y), double(info.floor_normal.z),
                     base ? base->path().c_str() : "None", ly == 128 ? 0. : double(128 - ly) / 128,
                     double(w.get_float(game.pawn, "GroundSpeed")), double(dt), double(pre.x), double(pre.y), double(pre.z));
    }

    Vec3 start(Vec3 above, float degrees, const Start& exact) {
        const Rot3 rot{0, int(std::lround(degrees * (65536.f / 360.f))), 0};
        auto place = [&](Vec3 p) {
            w.set_vec(game.pawn, "Location", p);
            w.set_vec(game.pawn, "Velocity", {});
            w.set_vec(game.pawn, "Acceleration", {});
            w.set_rot(game.pawn, "Rotation", rot);
            w.set_rot(game.pawn, "DesiredRotation", rot);
            w.set_rot(game.player_controller, "Rotation", rot);
        };
        place(above);
        if (!place_pawn_on_floor(w, game.pawn)) throw std::runtime_error("missing SP00 floor");
        const Vec3 anchor = exact.set ? exact.at : vec("Location");
        for (int i = 0; i < 3; ++i) tick(nullptr, 0, 128);
        place(anchor);
        std::printf("anchor %.9g %.9g %.9g\n", double(anchor.x), double(anchor.y), double(anchor.z));
        return anchor;
    }
};
}  // namespace

int main(int argc, char** argv) try {
    const char *data = std::getenv("ME_SP00_DATA"), *alc = std::getenv("ME_SP00_ALC");
    if (argc < 2 || !data || !alc) return std::fprintf(stderr, "usage: pc_oracle_host_trace <out.csv> (needs ME_SP00_DATA, ME_SP00_ALC)\n"), 2;
    Start forward, reverse, offcentre;
    for (int i = 2; i + 4 < argc; i += 5) {
        if (std::strcmp(argv[i], "--start")) return 2;
        auto& s = !std::strcmp(argv[i + 1], "forward") ? forward : !std::strcmp(argv[i + 1], "reverse") ? reverse : offcentre;
        s = {true, {std::strtof(argv[i + 2], nullptr), std::strtof(argv[i + 3], nullptr), std::strtof(argv[i + 4], nullptr)}};
    }
    MeRuntime runtime;
    if (!runtime.boot(data, "FRA", [](const auto&) {}, MeRuntime::Use::PrepareWorld)) throw std::runtime_error("boot failed");
    MeWorld session(runtime);
    std::string why;
    if (!session.prepare(alc, why)) throw std::runtime_error(why);
    session.world.configure_touch_broadphase(TouchBroadphaseMode::On);
    FILE* out = std::fopen(argv[1], "w");
    if (!out) throw std::runtime_error("cannot write the trace");
    std::fputs("label,tick,frame,dt,loc_x,loc_y,loc_z,vel_x,vel_y,vel_z,acc_x,acc_y,acc_z,rot_pitch,rot_yaw,rot_roll,view_yaw,physics,move_state,"
               "floor_x,floor_y,floor_z,base,input_forward,input_strafe,ground_speed,n_perform,n_walk,n_fall,n_step,step_dz,physics_dt,pre_x,pre_y,pre_z,post_y,post_z\n", out);
    Recorder r{session, session.world, session.start(), out};
    if (!r.game.error.empty() || !r.game.pawn) throw std::runtime_error("startup " + r.game.error);
    for (int i = 0; i < 30; ++i) r.tick(nullptr, 0, 128);

    const float roof = r.start({2989.5f, -7900, 5880}, 90, forward).z;
    float highest = roof;
    for (int i = 0; i < 50 && r.vec("Location").y < -7300; ++i) {
        r.tick("forward", i, 0);
        highest = std::max(highest, r.vec("Location").z);
    }
    r.start({2989.5f, -7355, 5800}, -90, reverse);
    for (int i = 0; i < 40 && r.vec("Location").y > -7720; ++i) r.tick("reverse", i, 0);
    std::printf("our engine: roof %.9g highest-roof %.9g reverse end z %.9g\n", double(roof), double(highest - roof), double(r.vec("Location").z));
    // The off-centre crossing: run on until it has fallen and landed.
    r.start({2974.638f, -7355, 5810}, -89.016f, offcentre);
    for (int i = 0; i < 45; ++i) r.tick("offcentre", i, 0);
    std::fclose(out);
    return 0;
} catch (const std::exception& e) {
    return std::fprintf(stderr, "%s\n", e.what()), 1;
}
