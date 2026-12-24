// What the controller of the player does around a scene and a load. Our side of cases_player.py.
#include "core/matinee.h"
#include "core/me_world.h"
#include "core/natives_engine.h"
#include "core/script.h"
#include "core/linker.h"
#include "core/vm.h"
#include "core/world.h"
#include "host.h"

using namespace amr;
using pcbench::Bench;

namespace {
template<bool Skip> pcbench::Maker cutscene() {
    return [](Bench& b) {
        return [&b] {
            auto& w = b.world;
            b.loose("ret") = 0;
            if (!w.get_bool(b.object("self"), "bCinematicMode") || !b.loose("say.allowed")) return;
            for (int n = 0; n < 2; ++n) {
                const auto k = std::to_string(n);
                auto* scene = b.object("scene" + k);
                if (!w.get_bool(scene, "bIsPlaying") || !w.get_bool(scene, "bIsSkippable")) continue;
                if (!Skip) { b.loose("ret") = 1; return; }
                float place;
                if (!matinee_skip_place(w.get_float(scene, "Position"), w.get_float(b.object("data" + k), "InterpLength"), &place)) continue;
                b.number("event.to" + k) = place;
                b.loose("event.jump" + k) = 1;
                b.number("event.fade") = .5f;
            }
        };
    };
}
const pcbench::Register skip("cutscene_skip", cutscene<true>()), check("cutscene_check", cutscene<false>());

const pcbench::Register loading("level_loading", [](Bench& b) {
    return [&b] {
        bool any = b.loose("say.queue") != 0;
        for (const char* level : {"level0", "level1"}) any |= me_level_on_its_way(b.world, b.object(level));
        b.loose("ret") = any;
    };
});
}  // namespace
