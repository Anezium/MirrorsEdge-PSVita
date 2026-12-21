// Replays a tape on our engine and writes the recorder's trace format. These
// rows are never PC data. Usage: pc_oracle_host_trace <tape> <out.csv> [--write-pose]
//
// `place` and `restore` run the native SetLocation, as the recorder does.
// --write-pose keeps the shortcut of the unit test harness instead: it writes
// Location and leaves Base and Floor alone.
// Needs ME_SP00_DATA and ME_SP00_ALC, like tests/unit/test_me_walking_collision.cpp.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/me_runtime.h"
#include "core/me_sp01.h"
#include "core/me_world.h"
#include "core/movement.h"
#include "core/natives_engine.h"
#include "core/player.h"
#include "core/props.h"

using namespace amr;

namespace {
struct Step { std::string op, label; std::vector<float> v; float at(size_t i) const { return i < v.size() ? v[i] : 0.f; } };

std::vector<Step> read_tape(const char* path) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error(std::string("cannot read ") + path);
    std::vector<Step> tape;
    for (std::string line; std::getline(in, line);) {
        std::istringstream text(line.substr(0, line.find('#')));
        Step s;
        if (!(text >> s.op >> s.label)) continue;
        for (float x; text >> x;) s.v.push_back(x);
        tape.push_back(std::move(s));
    }
    return tape;
}

struct Replay {
    MeWorld& session;
    World& w;
    GameStartup game;
    FILE* out;
    bool write_pose;
    unsigned frame = 0;
    Vec3 anchor{};
    static constexpr float dt = 1.f / 30;

    Vec3 vec(const char* name) { return w.get_vec(game.pawn, name); }

    static int stick(float axis) { return std::clamp(128 + int(std::lround(axis * 128)), 0, 255); }

    void tick(const char* label, int index, float forward, float strafe) {
        PadSample pad{};
        pad.dt = dt;
        pad.lx = stick(strafe);
        pad.ly = stick(-forward);
        const Vec3 pre = vec("Location");
        if (!session.tick_pad(pad)) throw std::runtime_error("SP00 replay paused");
        ++frame;
        if (!label) return;
        const Vec3 l = vec("Location"), v = vec("Velocity"), a = vec("Acceleration"), f = vec("Floor");
        const Rot3 r = w.get_rot(game.pawn, "Rotation"), view = w.get_rot(game.player_controller, "Rotation");
        Object* base = w.get_object(game.pawn, "Base");
        std::fprintf(out, "%s,%d,%u,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%d,%d,%d,%d,%d,%d,%.9g,%.9g,%.9g,%s,%.9g,%.9g,%.9g,"
                          ",,,,,%.9g,%.9g,%.9g,%.9g,,\n",
                     label, index, frame, double(dt), double(l.x), double(l.y), double(l.z), double(v.x), double(v.y), double(v.z),
                     double(a.x), double(a.y), double(a.z), r.pitch, r.yaw, r.roll, view.yaw,
                     w.get_byte(game.pawn, "Physics"), w.get_byte(game.pawn, "MovementState"),
                     double(f.x), double(f.y), double(f.z),
                     base ? base->path().c_str() : "None", double(forward), double(strafe),
                     double(w.get_float(game.pawn, "GroundSpeed")), double(dt), double(pre.x), double(pre.y), double(pre.z));
    }

    void face(int yaw) {
        const Rot3 rot{0, yaw, 0};
        w.set_rot(game.pawn, "Rotation", rot);
        w.set_rot(game.pawn, "DesiredRotation", rot);
        w.set_rot(game.player_controller, "Rotation", rot);
    }

    void place(Vec3 p) {
        if (write_pose) w.set_vec(game.pawn, "Location", p);
        else w.event_parms(game.pawn, "SetLocation", [&](Function* fn, uint8_t* parms) {
            for (auto* prop : fn->own_props)
                if (prop->pk == PropKind::Struct && (prop->prop_flags & CPF_Parm))
                    std::memcpy(parms + prop->offset, &p, sizeof p);
        });
        w.set_vec(game.pawn, "Velocity", {});
        w.set_vec(game.pawn, "Acceleration", {});
        const Vec3 got = vec("Location"), floor = vec("Floor");
        Object* base = w.get_object(game.pawn, "Base");
        std::printf("place (%.9g %.9g %.9g) got (%.9g %.9g %.9g) floor (%.4g %.4g %.4g) base %s\n", double(p.x), double(p.y), double(p.z),
                    double(got.x), double(got.y), double(got.z), double(floor.x), double(floor.y), double(floor.z),
                    base ? base->path().c_str() : "None");
    }

    void run(const Step& s) {
        if (s.op == "ready") {
            for (int quiet = 0, i = 0; quiet < int(s.at(1)) && i < int(s.at(0)); ++i) {
                tick(nullptr, 0, 0, 0);
                const Vec3 v = vec("Velocity");
                const bool idle = w.get_byte(game.pawn, "Physics") == PHYS_Walking && w.get_byte(game.pawn, "MovementState") == 1 &&
                    v.x == 0 && v.y == 0;
                quiet = idle ? quiet + 1 : 0;
            }
        } else if (s.op == "allow") {
            if (w.get_byte(game.player_controller, "bIgnoreMoveInput"))
                w.set_byte(game.player_controller, "bIgnoreMoveInput", 0);
        } else if (s.op == "place") {
            face(int(s.at(3)));
            place({s.at(0), s.at(1), s.at(2)});
        } else if (s.op == "anchor") {
            anchor = vec("Location");
        } else if (s.op == "restore") {
            face(w.get_rot(game.pawn, "Rotation").yaw);
            place(anchor);
        } else if (s.op == "ticks" || s.op == "pad") {
            for (int i = 0; i < int(s.at(0)); ++i) {
                tick(s.label.c_str(), i, s.at(1), s.at(2));
                const float y = vec("Location").y;
                if (s.at(4) != 0 && (s.at(4) > 0 ? y >= s.at(3) : y <= s.at(3))) break;
            }
        } else if (s.op != "status") throw std::runtime_error("unknown tape op " + s.op);
    }
};
}  // namespace

int main(int argc, char** argv) try {
    const char *data = std::getenv("ME_SP00_DATA"), *alc = std::getenv("ME_SP00_ALC");
    if (argc < 3 || !data || !alc)
        return std::fprintf(stderr, "usage: pc_oracle_host_trace <tape> <out.csv> [--write-pose] (needs ME_SP00_DATA, ME_SP00_ALC)\n"), 2;
    const auto tape = read_tape(argv[1]);
    MeRuntime runtime;
    if (!runtime.boot(data, "FRA", [](const auto&) {}, MeRuntime::Use::PrepareWorld)) throw std::runtime_error("boot failed");
    MeWorld session(runtime);
    std::string why;
    if (!session.prepare(alc, why)) throw std::runtime_error(why);
    session.world.configure_touch_broadphase(TouchBroadphaseMode::On);
    FILE* out = std::fopen(argv[2], "w");
    if (!out) throw std::runtime_error("cannot write the trace");
    std::fputs("label,tick,frame,dt,loc_x,loc_y,loc_z,vel_x,vel_y,vel_z,acc_x,acc_y,acc_z,rot_pitch,rot_yaw,rot_roll,view_yaw,physics,move_state,"
               "floor_x,floor_y,floor_z,base,input_forward,input_strafe,ground_speed,n_perform,n_walk,n_fall,n_step,step_dz,physics_dt,pre_x,pre_y,pre_z,post_y,post_z\n", out);
    Replay r{session, session.world, session.start(), out, argc > 3 && !std::strcmp(argv[3], "--write-pose")};
    if (!r.game.error.empty() || !r.game.pawn) throw std::runtime_error("startup " + r.game.error);
    for (const auto& step : tape) r.run(step);
    std::fclose(out);
    return 0;
} catch (const std::exception& e) {
    return std::fprintf(stderr, "%s\n", e.what()), 1;
}
