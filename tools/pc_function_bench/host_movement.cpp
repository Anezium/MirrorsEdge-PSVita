// The movement of the pawns (cases_walk.py). The class that moves them is private to the file.
#include "core/movement.cpp"
#include "host.h"

using namespace amr;
using pcbench::Bench;

namespace {
struct Mover {
    PawnShape shape{};
    PawnMovementInfo info{};
};
const pcbench::Register calc_velocity("calc_velocity", [](Bench& b) {
    auto* pawn = b.object("self");
    return [&b, pawn] {
        Mover m;
        TdPhysics td{b.world, pawn, m.shape, m.info};
        td.calc_velocity(b.number("dt"), b.number("limit"), b.number("friction"), b.loose("brake") != 0);
    };
});
}  // namespace
