// The cost of a link for a guard. The file is included, and not only linked, to reach its local functions: the library's
// copy is then never taken.
#include "core/actor_collision.h"
#include "core/me_trace.h"
#include "terrain.h"

// The floor under him is answered by the case.
namespace amr::me_trace {
inline bool given_floor(World&, Object*, Vec3 from, Vec3 to, Vec3 size, uint32_t flags, SweepHit& hit) {
    if (pcbench::Ground::here()) return pcbench::Ground::sweep(from, to, size, hit);
    auto& b = *pcbench::current;
    const float at[] = {from.x, from.y, from.z, to.x, to.y, to.z, size.x, size.y, size.z};
    for (int k = 0; k < 9; ++k) b.number("ray+" + std::to_string(4 * k)) = at[k];
    b.loose("flags") = flags;
    hit.normal.z = b.loose("wall") ? b.number("slope") : 0.f;
    hit.location.z = b.number("floor");
    return b.loose("wall") != 0;
}
template<class... Rest>
bool given_floor(World& w, Object* pawn, Vec3 from, Vec3 to, Vec3 size, uint32_t flags, SweepHit& hit, Rest&&...) {
    return given_floor(w, pawn, from, to, size, flags, hit);
}
}
#define movement_hit given_floor
#include "core/me_path.cpp"
#undef movement_hit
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
const pcbench::Register arrived("reached", [](Bench& b) {
    return [&b] {
        auto& w = b.world;
        auto *self = b.object("self"), *goal = b.loose("aimed") ? b.object("goal") : nullptr;
        w.set_float(standing_shape(w, self->cls), "CollisionHeight", w.get_float(b.object("tall"), "CollisionHeight"));
        w.set_float(standing_shape(w, w.linker().find_class("Engine.NavigationPoint")), "CollisionRadius", w.get_float(b.object("broad"), "CollisionRadius"));
        b.loose("ret") = reached(w, self, {b.number("point+0"), b.number("point+4"), b.number("point+8")}, goal);
    };
});
const pcbench::Register anchor("valid_anchor", [](Bench& b) {
    return [&b] { b.loose("ret") = valid_anchor(b.world, b.object("self")); };
});
}  // namespace
