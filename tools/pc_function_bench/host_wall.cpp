// The contact of a pawn with a wall. The file is included, not linked, to reach its local functions.
#include "core/movement.cpp"

#include "host.h"

using namespace amr;
using pcbench::Bench;

namespace {
// The pawn moves in an empty world.
const pcbench::Register wall("hit_wall", [](Bench& b) {
    return [&b] {
        auto& w = b.world;
        PawnMovementInfo info{};
        TdPhysics td{w, b.object("pawn"), {}, info};
        SweepHit h{};
        h.hit = true;
        h.actor = b.object("wall");
        h.normal = {b.number("normal+0"), b.number("normal+4"), b.number("normal+8")};
        td.hit_wall(h);
    };
});
const pcbench::Register sidestep("may_sidestep", [](Bench& b) {
    return [&b] {
        PawnMovementInfo info{};
        TdPhysics td{b.world, b.object("pawn"), {}, info};
        SweepHit h{};
        h.actor = b.object("other");
        b.loose("ret") = td.may_sidestep(h);
    };
});
const pcbench::Register turn("bot_rotation", [](Bench& b) {
    return [&b] {
        PawnMovementInfo info{};
        TdPhysics td{b.world, b.object("pawn"), {}, info};
        td.rotation(b.number("dt"), {});
    };
});
const pcbench::Register speed("bot_velocity", [](Bench& b) {
    return [&b] {
        PawnMovementInfo info{};
        TdPhysics td{b.world, b.object("pawn"), {}, info};
        td.calc_velocity(b.number("dt"), b.number("limit"), b.number("friction"), b.loose("brake"));
    };
});
}  // namespace
