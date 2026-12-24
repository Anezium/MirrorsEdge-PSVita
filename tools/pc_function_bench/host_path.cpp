// The cost of a link for a guard. The file is included, and not only linked, to reach its local functions: the library's
// copy is then never taken.
// What it asks of the map is answered by the case.
#include "core/me_navigation.h"
namespace amr {
Object* noted_nearby(World& w, Object* pawn, Vec3 point, bool start, float* away = nullptr, RouteRays* rays = nullptr);
Object* noted_on_link(World& w, Object* pawn, const std::vector<Object*>& route);
bool noted_clear_way(World& w, Object* pawn, Vec3 to, RouteRays* rays = nullptr);
bool noted_sight(World& w, Object* bot, Object* other);
}
#define me_nearby_node noted_nearby
#define me_node_on_link noted_on_link
#define me_bot_clear_way noted_clear_way
#define me_controller_sees noted_sight
#include "core/me_path.cpp"
#undef me_nearby_node
#undef me_node_on_link
#undef me_bot_clear_way
#undef me_controller_sees
#include "host.h"

namespace {
bool route_case = false;  // the other cases ask the map itself
amr::Object* numbered(const std::string& key) {
    const int n = int(pcbench::current->loose(key));
    return n < 0 ? nullptr : pcbench::current->object("n" + std::to_string(n));
}
}
amr::Object* amr::noted_nearby(World& w, Object* pawn, Vec3 point, bool start, float* away, RouteRays* rays) {
    if (!route_case) return me_nearby_node(w, pawn, point, start, away, rays);
    const std::string side = start ? "near" : "far";
    pcbench::current->event(side);
    auto* node = numbered(side);
    if (away) *away = node ? pcbench::current->number(side + "_away") : 0.f;
    return node;
}
amr::Object* amr::noted_on_link(World& w, Object* pawn, const std::vector<Object*>& route) {
    return route_case ? nullptr : me_node_on_link(w, pawn, route);
}
bool amr::noted_clear_way(World& w, Object* pawn, Vec3 to, RouteRays* rays) { return !route_case && me_bot_clear_way(w, pawn, to, rays); }
#ifndef BENCH_BEFORE_GUARD_MOVES
bool amr::noted_sight(World& w, Object* bot, Object* other) {
    if (!route_case) return me_controller_sees(w, bot, other);
    pcbench::current->event("sight");
    return pcbench::current->loose("seen") != 0;
}
#endif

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
const pcbench::Register gait("bot_gait", [](Bench& b) {
    return [&b] { me_tick_bot_gait(b.world, b.object("pawn"), b.object("self"), b.number("dt")); };
});
#ifndef BENCH_BEFORE_GUARD_MOVES
const pcbench::Register leap("bot_leap", [](Bench& b) {
    return [&b] { me_force_bot_speed(b.world, b.object("pawn")); };
});
#endif
const pcbench::Register timeout("move_timeout", [](Bench& b) {
    return [&b] {
#ifndef BENCH_BEFORE_GUARD_MOVES
        const Vec3 way = vector(b, "way");
#else
        const Vec3 way = vector(b, "way"), at = b.world.get_vec(b.object("pawn"), "Location");  // it took the place
        if (at.x != 0.f || at.y != 0.f || at.z != 0.f) throw std::runtime_error("he must stand at zero");
#endif
        b.world.set_float(b.object("bot"), "MoveTimer", move_timeout(b.world, b.object("bot"), b.object("pawn"), way));
    };
});
// 0 no route, 1 a route, 2 and more one node alone. The end of a route, its length, and the nodes it comes through.
const pcbench::Register way_there("bot_path", [](Bench& b) {
    return [&b] {
        auto& w = b.world;
        auto *bot = b.object("bot"), *goal = b.loose("free") == 1 ? nullptr : b.object(b.loose("free") ? "n5" : "goal");
        const std::vector<uint8_t> kept(bot->props, bot->props + bot->cls->props_size);  // the caller, on the PC, writes there
        route_case = true;
        w.set_object(bot, "RouteGoal", nullptr);
#ifdef BENCH_BEFORE_GUARD_MOVES
        auto* first = find_path(w, bot, goal, vector(b, "point"), int(b.loose("limit")), b.loose("partial"));
#else
        auto* first = find_path(w, bot, goal, vector(b, "point"), int(b.loose("limit")));
#endif
        route_case = false;
        auto* end = w.get_object(bot, "RouteGoal");
        const auto index = [&](Object* o) { for (int n = 0; n < 6; ++n) if (o == b.object("n" + std::to_string(n))) return n; return -2; };
        const auto held = [&](const char* who, const char* field) { auto* o = w.get_object(b.object(who), field); return o ? uint32_t(index(o) + 1) & 0xFF : 0u; };
        b.loose("stand") = held("pawn", "Anchor");
        b.loose("last") = held("pawn", "LastAnchor");
        if (!b.loose("free")) b.loose("prey_last") = held("goal", "LastAnchor");
        for (int n = 0; n < 6; ++n) {
            auto* o = w.get_object(b.object("n" + std::to_string(n)), "AnchoredPawn");
            if (!n) b.loose("held") = 0;
            b.loose("held") |= uint32_t(!o ? 0 : o == b.object("corpse") ? 1 : o == b.object("pawn") ? 2 : 3) << 4 * n;
        }
        b.loose("found") = !first ? 0 : end ? 1 : 2 + index(first);
        const float length = w.get_float(bot, "RouteDist");
        array_resize(object_array(w, bot, "RouteCache"), 0, sizeof(Object*));
        std::memcpy(bot->props, kept.data(), kept.size());
        for (int n = 0; n < 6; ++n) w.set_object(b.object("n" + std::to_string(n)), "nextOrdered", nullptr);
        if (!first || !end) return;
        b.number("long") = length;
        uint32_t through = 0;
        int at = 0;
        for (auto* p = end; p && at < 8; p = w.get_object(p, "previousPath")) through |= uint32_t(index(p) + 1) << 4 * at++;
        b.loose("through") = through;
        w.set_float(b.object("pawn"), "NextPathRadius", 0.f);  // set on the PC by the function that cuts the route
    };
});
}  // namespace
