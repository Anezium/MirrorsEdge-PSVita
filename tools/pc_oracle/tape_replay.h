// Plays a recorder tape on our engine. Shared by pc_oracle_host_trace and the
// unit test that compares us with the recorded PC runs. The tape format is
// described at the top of tapes/sp00_stairs.tape.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <functional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/me_sp01.h"
#include "core/me_world.h"
#include "core/movement.h"
#include "core/natives_engine.h"
#include "core/player.h"
#include "core/props.h"

namespace amr {
struct TapeStep {
    std::string op, label;
    std::vector<float> v;
    float at(size_t i) const { return i < v.size() ? v[i] : 0.f; }
};

inline std::vector<TapeStep> read_tape(const std::string& path) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("cannot read " + path);
    std::vector<TapeStep> tape;
    for (std::string line; std::getline(in, line);) {
        std::istringstream text(line.substr(0, line.find('#')));
        TapeStep s;
        if (!(text >> s.op >> s.label)) continue;
        for (float x; text >> x;) s.v.push_back(x);
        tape.push_back(std::move(s));
    }
    return tape;
}

inline bool use_story_rules(World& w) {
    for (auto& file : const_cast<ConfigDb*>(w.game_config())->files)
        for (auto& section : file.sections) {
            const auto* map = section.find("FileName");
            if (!map || map->value != "Tutorial_p") continue;
            for (auto& key : section.keys)
                if (key.key == "GameMode") return key.value = "TdGame.TdSPStoryGame", true;
        }
    throw std::runtime_error("no GameMode for Tutorial_p");
}

struct TapeReplay {
    MeWorld& session;
    World& w;
    // The recorder opens the map directly, so the PC plays it with the default
    // story rules. The tutorial rules would lock the stick between lessons.
    bool story_rules = use_story_rules(session.world);
    MeHud& hud = session.enable_hud(MeHudLanguage::FRA);  // also runs the level script's input locks
    GameStartup game = session.start();
    bool write_pose = false;
    std::function<void(const char* label, int index, float forward, float strafe, Vec3 before)> sample;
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
        hud.tick(33);
        if (!session.tick_pad(pad)) throw std::runtime_error("tape replay paused");
        ++frame;
        if (label && sample) sample(label, index, forward, strafe, pre);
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
    }

    void run(const TapeStep& s) {
        if (s.op == "ready") {
            // The same condition as the recorder, so both wait for the intro.
            int quiet = 0;
            for (int i = 0; quiet < int(s.at(1)) && i < int(s.at(0)); ++i) {
                tick(nullptr, 0, 0, 0);
                const Vec3 v = vec("Velocity");
                const bool idle = w.get_byte(game.pawn, "Physics") == PHYS_Walking && w.get_byte(game.pawn, "MovementState") == 1 &&
                    !w.get_byte(game.player_controller, "bIgnoreMoveInput") && v.x == 0 && v.y == 0;
                quiet = idle ? quiet + 1 : 0;
            }
            if (quiet < int(s.at(1))) throw std::runtime_error("the player never got control");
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
}  // namespace amr
