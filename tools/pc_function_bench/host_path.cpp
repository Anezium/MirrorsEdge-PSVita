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
}  // namespace
