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
#endif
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
