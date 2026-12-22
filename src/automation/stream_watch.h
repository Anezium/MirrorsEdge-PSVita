#pragma once

#include "core/player.h"
#include "vita/me_sp01_vita.h"
#include <cstdio>
#include <fstream>
#ifdef __vita__
#include <psp2/kernel/processmgr.h>
#endif

namespace amr::vita {

// Read-only QA markers. The route file identifies authored actions, never
// drives a pin or changes which actor gets loaded.
struct StreamWatch {
    struct Marker { std::string package; int index; std::string key; };
    std::vector<Marker> markers;
    std::string destination;
    uint64_t ride = 0, landing = 0, loaded = 0, signal = 0, exit = 0, request = 0;
    FILE* log = nullptr;

    static uint64_t clock(World& w) {
#ifdef __vita__
        return sceKernelGetProcessTimeWide();
#else
        return uint64_t(w.frame())*1000000/30;
#endif
    }

    void open(const char* path, FILE* out, Sp01VitaSession& game) {
        if (!path) return;
        log = out;
        std::ifstream input(path);
        Marker m;
        while (input >> m.package >> m.index >> m.key) {
            if (m.key == "destination") destination = m.package;
            else markers.push_back(m);
        }
        if (destination.empty()) return;
        game.set_stream_observer([this,&game](const StreamingEvent& e) {
            if (!exit || !e.visible || e.package != destination) return;
            auto& w = game.story().scene.world;
            const auto t = clock(w);
            std::fprintf(log, "stream_exit_ready world=%d level=%s from_touch_ms=%.3f from_request_ms=%.3f\n",
                         w.frame(), destination.c_str(), (t-exit)/1000., request ? (t-request)/1000. : -1.);
            exit = request = 0;
        });
    }

    void action(Sp01VitaSession& game, Object* op, int pin) {
        if (!op || !op->package) return;
        for (const auto& m : markers) {
            if (m.index != op->export_index+1 || m.package != op->package->name()) continue;
            auto& w = game.story().scene.world;
            const auto t = clock(w);
            auto* pc = w.local_player() ? w.local_player()->controller() : nullptr;
            auto* pawn = pc ? w.get_object(pc, "Pawn") : nullptr;
            const auto pos = pawn ? w.get_vec(pawn, "Location") : Vec3{};
            std::fprintf(log, "stream_marker world=%d action=%s pin=%d us=%llu xyz=%.1f,%.1f,%.1f\n",
                         w.frame(), m.key.c_str(), pin, (unsigned long long)t, pos.x, pos.y, pos.z);
            if (m.key == "ride" && pin == 0) {
                ride = t;
                joined_early = false;
                landing = loaded = signal = 0;
            } else if (m.key == "loaded") loaded = t;
            else if (m.key == "signal") signal = t;
            else if (m.key == "join" && ride && !signal && !landing) landing = t;
            else if (m.key == "join" && ride && signal && !landing) {
                // A fast load can supply the first impulse before the lift arrives.
                if (joined_early) landing = t;
                joined_early = !joined_early;
            } else if (m.key == "door" && pin == 0 && ride && landing) {
                std::fprintf(log, "stream_door world=%d ride_ms=%.3f wait_ms=%.3f wait_levels_ms=%.3f "
                             "wait_signal_ms=%.3f\n", w.frame(), (landing-ride)/1000., (t-landing)/1000.,
                             loaded > landing ? (loaded-landing)/1000. : 0.,
                             signal > landing ? (signal-landing)/1000. : 0.);
                ride = 0;
            } else if (m.key == "exit") {
                exit = t;
                request = 0;
                std::fprintf(log, "stream_exit world=%d level=%s missing=%d\n", w.frame(), destination.c_str(),
                             int(!game.story().streaming->level_visible(destination)));
            } else if (m.key == "request") request = t;
        }
    }

private:
    bool joined_early = false;
};

} // namespace amr::vita
