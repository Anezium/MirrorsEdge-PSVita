// The cost of a link for a guard. The file is included, and not only linked, to reach its local functions: the library's
// copy is then never taken.
#include "core/me_path.cpp"
#include "host.h"

using pcbench::Bench;
using namespace amr;

namespace {
const pcbench::Register cost("path_cost", [](Bench& b) {
    return [&b] {
        auto& w = b.world;
        Object *spec = b.object("spec"), *pawn = b.object("pawn"), *bot = b.object("bot"), *from = b.object("from"), *to = b.object("to");
        const Travel travel(w, bot, pawn, w.get_object(pawn, "Anchor"), w.get_object(bot, "MoveGoal"), w.get_vec(to, "Location"));
        const NodeFields named(nullptr);
        Leaving leaving{w.get_object(from, "previousPath"), from, named, named, false};
        b.loose("ret") = uint32_t(travel.cost(spec, path::SpecFields(nullptr), leaving, to, named));
    };
});
const pcbench::Register falls("link_falls", [](Bench& b) {
    return [&b] { b.loose("ret") = falls_down(b.object("link")); };
});
void tell(Bench& b, const Takeoff& t) {
    b.number("ret") = t.speed;
    b.number("place+0") = t.at.x;
    b.number("place+4") = t.at.y;
    b.number("place+8") = t.at.z;
}
const pcbench::Register edge("link_speed", [](Bench& b) {
    return [&b] { tell(b, off_the_edge(b.world, b.object("link"), b.number("gravity"))); };
});
const pcbench::Register should("should_force_speed", [](Bench& b) {
    return [&b] { b.loose("ret") = takeoff(b.world, b.object("bot"), b.object("self"), b.number("gravity")).has_value(); };
});
const pcbench::Register forced("forced_speed", [](Bench& b) {
    return [&b] { tell(b, takeoff(b.world, b.object("bot"), b.object("self"), b.number("gravity")).value()); };
});
}  // namespace
