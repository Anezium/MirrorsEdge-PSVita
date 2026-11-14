// Host probe for the engine world: loads the script and level packages,
// instantiates objects, adopts the level actors, applies the coalesced config
// before the level objects, starts the game (GameInfo, local player, pawn) and
// runs N ticks. Prints what ran and every script error met, grouped.
//
//   amr_world <dir> [--ticks N] [--dt S] [--level Pkg]... [--errors N]
//             [--coalesced FILE]
//
// Default levels: Chapter1_L1_P (persistent, holds WorldInfo) and
// Chapter1_L1_Doctor_Ins (the orphanage hallway). Without --coalesced the tool
// looks for Coalesced_INT.bin in the packages directory and its parent.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "core/config.h"
#include "core/game.h"
#include "core/instance.h"
#include "core/natives_engine.h"
#include "core/world.h"

using namespace amr;

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr,
                     "usage: %s <dir> [--ticks N] [--dt S] [--level Pkg]... [--errors N] "
                     "[--coalesced FILE]\n",
                     argv[0]);
        return 2;
    }
    std::string dir = argv[1];
    int ticks = 90;
    float dt = 1.f / 30.f;
    size_t max_errors = 40;
    std::vector<std::string> levels;
    std::string coalesced;
    for (int i = 2; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--ticks") && i + 1 < argc) ticks = std::atoi(argv[++i]);
        else if (!std::strcmp(argv[i], "--dt") && i + 1 < argc) dt = float(std::atof(argv[++i]));
        else if (!std::strcmp(argv[i], "--level") && i + 1 < argc) levels.push_back(argv[++i]);
        else if (!std::strcmp(argv[i], "--errors") && i + 1 < argc) max_errors = std::stoul(argv[++i]);
        else if (!std::strcmp(argv[i], "--coalesced") && i + 1 < argc) coalesced = argv[++i];
    }
    if (levels.empty()) levels = {"Chapter1_L1_P", "Chapter1_L1_Doctor_Ins"};
    if (coalesced.empty()) {
        for (const std::string& guess : {dir + "/Coalesced_INT.bin", dir + "/../Coalesced_INT.bin"}) {
            if (std::FILE* f = std::fopen(guess.c_str(), "rb")) {
                std::fclose(f);
                coalesced = guess;
                break;
            }
        }
    }

    std::vector<std::string> pkgs = {"Core", "Engine", "GameFramework", "IpDrv", "GFxUI", "Kynapse", "AliceGame"};
    pkgs.insert(pkgs.end(), levels.begin(), levels.end());
    Linker lk;
    for (const auto& n : pkgs) {
        std::string err;
        auto p = Package::load_file(dir + "/" + n + ".upk", &err);
        if (!p) {
            std::fprintf(stderr, "%s: %s\n", n.c_str(), err.c_str());
            return 1;
        }
        lk.add_package(std::move(p));
    }
    lk.link();
    ConfigDb config;
    bool have_config = false;
    std::string config_error;
    if (!coalesced.empty()) have_config = load_coalesced(coalesced, &config, &config_error);
    InstanceStats ist;
    ConfigStats cfg_stats;
    instantiate_all(lk, &ist, [&] {
        if (have_config) cfg_stats = apply_config(lk, config, config);
    });
    if (have_config)
        std::printf("config %s: %d keys, %d properties applied, %d inherited; applied before the "
                    "level objects\n",
                    coalesced.c_str(), config.keys, cfg_stats.props_applied,
                    cfg_stats.props_inherited);
    else if (!coalesced.empty())
        std::printf("config %s not readable (%s); level objects use cooked defaults\n",
                    coalesced.c_str(), config_error.c_str());
    else
        std::printf("config: no Coalesced_INT.bin found; level objects use cooked defaults\n");

    Vm vm(lk);
    vm.register_core_natives();
    World world(lk, vm);
    world.register_natives();
    register_engine_actor_natives(vm, world);
    std::string err;
    if (!world.adopt_levels(levels, &err)) {
        std::fprintf(stderr, "adopt_levels: %s\n", err.c_str());
        return 1;
    }
    std::printf("level actors %zu, WorldInfo %s\n", world.actors().size(), world.world_info()->path().c_str());

    auto t0 = std::chrono::steady_clock::now();
    GameStartup game = start_game(world, vm);
    auto t1 = std::chrono::steady_clock::now();
    const uint64_t steps_bp = vm.stats().steps;
    std::printf("game class %s\n", game.game_class.c_str());
    if (game.game)
        std::printf("WorldInfo.Game %s (class %s)\n", game.game->path().c_str(),
                    game.game->cls ? game.game->cls->path().c_str() : "?");
    else
        std::printf("WorldInfo.Game None (%s)\n", game.error.c_str());
    Class* pc_class = lk.find_class("Engine.PlayerController");
    Class* pawn_class = lk.find_class("Engine.Pawn");
    int controllers = 0, pawns = 0;
    for (Object* a : world.actors()) {
        if (!world.is_live(a) || !a->cls) continue;
        if (pc_class && a->is_a(pc_class)) ++controllers;
        if (pawn_class && a->is_a(pawn_class)) ++pawns;
    }
    if (game.player_controller)
        std::printf("player controller %s (class %s); controllers in the world %d\n",
                    game.player_controller->path().c_str(),
                    game.player_controller->cls ? game.player_controller->cls->path().c_str() : "?",
                    controllers);
    else
        std::printf("player controller None (%s); controllers in the world %d\n",
                    game.error.c_str(), controllers);
    if (game.pawn) {
        const Vec3 loc = world.get_vec(game.pawn, "Location");
        const Rot3 rot = world.get_rot(game.pawn, "Rotation");
        std::printf("pawn %s (class %s) at (%.2f, %.2f, %.2f) rotation (%d, %d, %d); pawns %d\n",
                    game.pawn->path().c_str(),
                    game.pawn->cls ? game.pawn->cls->path().c_str() : "?", loc.x, loc.y, loc.z,
                    rot.pitch, rot.yaw, rot.roll, pawns);
    } else {
        std::printf("pawn None; pawns %d\n", pawns);
    }
    if (game.player_start)
        std::printf("player start %s at PlayerStart location (%.2f, %.2f, %.2f)\n",
                    game.player_start->path().c_str(),
                    world.get_vec(game.player_start, "Location").x,
                    world.get_vec(game.player_start, "Location").y,
                    world.get_vec(game.player_start, "Location").z);
    else
        std::printf("player start None\n");
    std::printf("startup: %.1f ms, %llu steps, %zu actors live, %zu steps recorded\n",
                std::chrono::duration<double, std::milli>(t1 - t0).count(),
                (unsigned long long)steps_bp, world.actors().size(), game.steps.size());
    for (const std::string& s : game.steps) std::printf("  | %s\n", s.c_str());

    for (int i = 0; i < ticks; ++i) world.tick(dt);
    auto t2 = std::chrono::steady_clock::now();
    const double tick_ms = std::chrono::duration<double, std::milli>(t2 - t1).count();
    std::printf("%d ticks of %.4f s: %.1f ms total, %.3f ms per tick, %llu steps per tick\n", ticks, dt,
                tick_ms, ticks ? tick_ms / ticks : 0.0,
                (unsigned long long)(ticks ? (vm.stats().steps - steps_bp) / uint64_t(ticks) : 0));

    int in_state = 0, running_code = 0, with_timers = 0;
    for (Object* a : world.actors()) {
        StateFrame& sf = vm.state_of(a);
        if (sf.state) ++in_state;
        if (sf.code_offset >= 0 || sf.latent) ++running_code;
        Property* tp = world.prop("Timers");
        if (tp && reinterpret_cast<ScriptArray*>(a->props + tp->offset)->num > 0) ++with_timers;
    }
    std::printf("actors %zu: in a state %d, state code pending %d, with timers %d; game time %.3f s\n",
                world.actors().size(), in_state, running_code, with_timers, world.time());

    std::vector<std::pair<int, std::string>> errs;
    for (const auto& kv : world.event_errors()) errs.emplace_back(kv.second, kv.first);
    std::sort(errs.rbegin(), errs.rend());
    std::printf("script error groups %zu\n", errs.size());
    for (size_t i = 0; i < errs.size() && i < max_errors; ++i)
        std::printf("  %6d  %s\n", errs[i].first, errs[i].second.c_str());
    std::printf("vm log lines %zu\n", vm.log().size());
    for (size_t i = 0; i < vm.log().size() && i < 60; ++i) std::printf("  | %s\n", vm.log()[i].c_str());
    return 0;
}
