// The cost of a link for a guard. The file is included, and not only linked, to reach its local functions: the library's
// copy is then never taken.
#include "core/actor_collision.h"
#include "core/me_navigation.h"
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
namespace amr {
// The ways that are clear, and the anchor, are answered by the case too.
inline bool given_way(World&, Object*, Vec3 to, RouteRays*) {
    uint32_t at[3];
    std::memcpy(at, &to, sizeof at);
    return ((at[0] ^ at[1] ^ at[2] ^ pcbench::current->loose("ways")) * 2654435761u >> 13 & 3) != 0;
}
inline Object* given_link(World&, Object*, const std::vector<Object*>&) { return nullptr; }
inline void given_anchor(World& w, Object* pawn, Object* node) { w.set_object(pawn, "Anchor", node); }
}
#define movement_hit given_floor
#define me_bot_clear_way given_way
#define me_node_on_link given_link
#define me_set_bot_anchor given_anchor
#include "core/me_path.cpp"
#undef movement_hit
#undef me_bot_clear_way
#undef me_node_on_link
#undef me_set_bot_anchor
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
const pcbench::Register corner("node_destination", [](Bench& b) {
    return [&b] {
        const Vec3 at = destination(b.world, b.object("bot"), b.object("pawn"), b.object("self"));
        b.number("out+0") = at.x;
        b.number("out+4") = at.y;
        b.number("out+8") = at.z;
    };
});
const pcbench::Register leg("take_leg", [](Bench& b) {
    return [&b] {
        auto& w = b.world;
        auto *self = b.object("self"), *pawn = b.object("pawn"), *goal = b.object("node0");
        start_move<true>(b.vm, self, pawn, goal, w.get_vec(goal, "Location"), nullptr, b.number("offset"), false);
        b.vm.state_of(self).latent = nullptr;
    };
});
const pcbench::Register route("set_route", [](Bench& b) {
    return [&b] {
        auto& w = b.world;
        auto *self = b.object("self"), *pawn = b.object("pawn");
        auto& cache = object_array(w, self, "RouteCache");
        const auto whole = cache;
        cache.num = 0;
        RouteRays rays(w.get_vec(pawn, "Location"));
        set_route(w, self, pawn, b.object("node3"), b.number("start_away"), b.number("end_away"), rays);
        b.loose("count") = uint32_t(cache.num);
        for (int n = 0; n < 4; ++n) {
            uint32_t who = 9;
            for (uint32_t k = 0; n < cache.num && k < 4; ++k)
                if (static_cast<Object**>(cache.data)[n] == b.object("node" + std::to_string(k))) who = k;
            b.loose("way" + std::to_string(n)) = who;
        }
        if (cache.data != whole.data) throw std::runtime_error("the route has moved");
        cache.num = whole.num;
    };
});
}  // namespace
