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
#include "core/me_navigation.h"
#include "host.h"
namespace amr {
// The anchor and the two rays of a clear way have their own cases: here the anchors are recorded and the way is an answer.
inline int step_of(const std::function<bool(Object*)>& is) {
    for (int k = 0; k < 3; ++k) if (is(pcbench::current->object("node" + std::to_string(k)))) return k;
    throw std::runtime_error("not a node of the route");
}
inline void given_anchor(World&, Object*, Object* node) {
    auto& past = pcbench::current->loose("anchored");
    past = 4 * past + 1 + step_of([&](Object* o) { return o == node; });
}
inline bool given_way(World& w, Object*, Vec3 to, RouteRays*) {
    return pcbench::current->loose("clear" + std::to_string(step_of([&](Object* o) { const Vec3 at = w.get_vec(o, "Location"); return at.x == to.x && at.y == to.y && at.z == to.z; })));
}
}
#define movement_hit given_floor
#define me_set_bot_anchor given_anchor
#define me_bot_clear_way given_way
#include "core/me_path.cpp"
#undef me_bot_clear_way
#undef me_set_bot_anchor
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
#ifndef BENCH_BEFORE_REPAIRS
const pcbench::Register arrived("reached", [](Bench& b) {
    return [&b] {
        auto& w = b.world;
        auto *self = b.object("self"), *goal = b.loose("aimed") ? b.object("goal") : nullptr;
        w.set_float(standing_shape(w, self->cls), "CollisionHeight", w.get_float(b.object("tall"), "CollisionHeight"));
        w.set_float(standing_shape(w, w.linker().find_class("Engine.NavigationPoint")), "CollisionRadius", w.get_float(b.object("broad"), "CollisionRadius"));
        b.loose("ret") = reached(w, self, {b.number("point+0"), b.number("point+4"), b.number("point+8")}, goal);
    };
});
#endif
// The route has its `count` nodes again before each row.
template<class Run>
auto on_route(Bench& b, Run run) {
    return [&b, run] {
        auto& route = object_array(b.world, b.object("bot"), "RouteCache");
        const int count = int(b.loose("count"));
        array_resize(route, count, sizeof(Object*));
        for (int k = 0; k < count; ++k) static_cast<Object**>(route.data)[k] = b.object("node" + std::to_string(k));
        b.loose("anchored") = 0;
        run(b, b.world, b.object("bot"), b.object("self"));
        b.loose("dropped") = count - route.num;
    };
}
const pcbench::Register skip("skip_node", [](Bench& b) {
    return on_route(b, [](Bench& b, World& w, Object* bot, Object* self) { b.loose("ret") = can_skip_node(w, bot, self, b.loose("marked")); });
});
#ifndef BENCH_BEFORE_NODES
const pcbench::Register drop("drop_node", [](Bench& b) {
    return on_route(b, [](Bench&, World& w, Object* bot, Object* self) { drop_node(w, bot, self); });
});
#endif
#ifndef BENCH_BEFORE_NODES
const pcbench::Register landed("landed_nodes", [](Bench& b) {
    return on_route(b, [](Bench&, World& w, Object* bot, Object* self) { drop_landed_nodes(w, bot, self); });
});
#endif
const pcbench::Register orders("move_orders", [](Bench& b) {
    return on_route(b, [](Bench& b, World& w, Object* bot, Object* self) {
        b.loose("ret") = walk_toward(w, bot, self, {b.number("point+0"), b.number("point+4"), b.number("point+8")}, b.object("node0"));
    });
});
#ifndef BENCH_BEFORE_REPAIRS
const pcbench::Register under("under_the_place", [](Bench& b) {
    return [&b] {
        b.loose("ret") = !out_of_reach(b.world, b.object("self"), {b.number("delta+0"), b.number("delta+4"), b.number("delta+8")}, b.loose("aimed") ? b.object("goal") : nullptr);
    };
});
#endif
const pcbench::Register anchor("valid_anchor", [](Bench& b) {
    return [&b] { b.loose("ret") = valid_anchor(b.world, b.object("self")); };
});

// The moves of the policemen (guard_moves.py).
Vec3 vector(Bench& b, const std::string& key) { return {b.number(key + "+0"), b.number(key + "+4"), b.number(key + "+8")}; }

#ifndef BENCH_BEFORE_GUARD_MOVES
const pcbench::Register turn("turn_running", [](Bench& b) {
    return [&b] { b.loose("ret") = turn_running(b.world, b.object("bot"), b.object("pawn"), vector(b, "point"), b.number("away")); };
});
const pcbench::Register colleague("colleague_stands", [](Bench& b) {
    return [&b] { b.loose("ret") = me_colleague_stands_at(b.world, b.object("self"), vector(b, "point")); };
});
const pcbench::Register forced("forced_to_walk", [](Bench& b) {
    return [&b] { b.loose("ret") = forced_to_walk(b.world, b.object("bot"), int(b.loose("i"))); };
});
const pcbench::Register lining("line_up", [](Bench& b) {
    return [&b] { line_up(b.world, b.object("bot"), b.object("pawn"), vector(b, "delta"), b.number("away")); };
});
const pcbench::Register passed("passed_move_node", [](Bench& b) {
    return [&b] { b.loose("ret") = passed_move_node(b.world, b.object("pawn"), b.object("node"), vector(b, "next")); };
});
const pcbench::Register facing("facing_wanted", [](Bench& b) {
    return [&b] { b.loose("ret") = facing_wanted(b.world, b.object("pawn")); };
});
#endif
Vec3 aim_of(Vec3 (*f)(World&, Object*, Object*, Vec3, Vec3, float), Bench& b) {
    return f(b.world, b.object("bot"), b.object("pawn"), b.world.get_vec(b.object("pawn"), "Location"), vector(b, "point"), b.number("away"));
}
// Before me/guard-moves the kind of the goal counted. None is a free point.
Vec3 aim_of(Vec3 (*f)(World&, Object*, Object*, Vec3, Vec3, Object*), Bench& b) {
    return f(b.world, b.object("bot"), b.object("pawn"), b.world.get_vec(b.object("pawn"), "Location"), vector(b, "point"), nullptr);
}
const pcbench::Register aim("path_aim", [](Bench& b) {
    return [&b] { b.world.set_vec(b.object("pawn"), "aimPos", aim_of(&path_aim, b)); };
});
// The whole step of a policeman. Only what it asks of the scripts is kept: his fields are put back.
const pcbench::Register step("step_scripts", [](Bench& b) {
    return [&b] {
        std::vector<std::pair<Object*, std::vector<uint8_t>>> kept;
        for (auto* o : {b.object("pawn"), b.object("bot")}) kept.push_back({o, {o->props, o->props + o->cls->props_size}});
        b.loose("ret") = walk_toward(b.world, b.object("bot"), b.object("pawn"), vector(b, "point"), nullptr);
        for (auto& [o, props] : kept) std::memcpy(o->props, props.data(), props.size());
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
const pcbench::Register takes_off("forced_speed", [](Bench& b) {
    return [&b] { tell(b, takeoff(b.world, b.object("bot"), b.object("self"), b.number("gravity")).value()); };
});
}  // namespace
