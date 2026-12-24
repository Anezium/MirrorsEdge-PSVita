// The functions of the pawn that no script calls by itself, or that need something set up first.
#include "core/me_parkour.h"
#include "core/natives_engine.h"
#include "core/world.h"
#include "core/linker.h"
#include "core/script.h"
#include "core/vm.h"
#include "host.h"
#include <cstring>

using namespace amr;
using pcbench::Bench;

namespace {
const pcbench::Register physics("set_physics", [](Bench& b) {
    auto* pawn = b.object("self");
    const auto slide = names().make("SlideOffLedge");
    return [&b, pawn, slide] {
        b.world.set_timer(pawn, 5.f, false, slide, pawn);
        actor_set_physics(b.world, pawn, uint8_t(b.loose("to")));
        b.loose("cleared") = !b.world.is_timer_active(pawn, slide, pawn);
    };
});
const pcbench::Register special("tick_special", [](Bench& b) {
    auto* pawn = b.object("self");
    return [&b, pawn] {
        // Ours does the work of three functions of the PC. What the two others keep goes back to where it was.
        const float speed = b.world.get_float(pawn, "ASPollTimer"), sound = b.world.get_float(pawn, "ReverbVolumeTimer");
        me_tick_pawn_special(b.world, pawn, b.number("dt"));
        b.world.set_float(pawn, "ASPollTimer", speed);
        b.world.set_float(pawn, "ReverbVolumeTimer", sound);
    };
});
const pcbench::Register legs("leg_matrix", [](Bench& b) {
    auto* pawn = b.object("self");
    auto* fn = b.world.linker().find_function(pawn->cls, names().make("UpdateLegToWorldMatrix"));
    if (!fn) throw std::runtime_error("no UpdateLegToWorldMatrix");
    return [&b, pawn, fn] {
        int32_t yaw = int32_t(b.loose("yaw"));
        b.vm.call(pawn, fn, reinterpret_cast<uint8_t*>(&yaw), true);
        // Our matrix starts at the component, the one of the PC at the bones: RotOrigin (0, -16384, 16384) lies between.
        auto* mesh = b.object("mesh");
        float m[4][4];
        auto* at = mesh->props + b.world.prop_of(mesh, "LocalToLegRotatedWorld")->offset;
        std::memcpy(m, at, sizeof m);
        for (int k = 0; k < 3; ++k) {
            const float x = m[0][k], y = m[1][k], z = m[2][k];
            m[0][k] = 0.f - y;
            m[1][k] = 0.f - z;
            m[2][k] = x;
        }
        std::memcpy(at, m, sizeof m);
    };
});
}  // namespace
