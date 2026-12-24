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
// As the script asks: through the native, with its offset.
const pcbench::Register walks("forced_walk_native", [](Bench& b) {
    auto* bot = b.object("bot");
    auto* fn = b.world.linker().find_function(bot->cls, names().make("IsForcedToWalkToNextNode"));
    if (!fn || !fn->return_prop) throw std::runtime_error("no IsForcedToWalkToNextNode");
    return [&b, bot, fn] {
        std::vector<uint8_t> parms(size_t(fn->props_size) + 16, 0);
        std::memcpy(parms.data() + fn->own_props.front()->offset, &b.loose("offset"), 4);
        b.vm.call(bot, fn, parms.data(), true);
        b.loose("ret") = bool_get(fn->return_prop, parms.data() + fn->return_prop->offset);
    };
});
const pcbench::Register left("points_left", [](Bench& b) {
    auto* bot = b.object("self");
    auto* fn = b.world.linker().find_function(bot->cls, names().make("PointsLeftInPath"));
    if (!fn || !fn->return_prop) throw std::runtime_error("no PointsLeftInPath");
    return [&b, bot, fn] {
        array_resize(object_array(b.world, bot, "RouteCache"), int(b.loose("route+548")), sizeof(Object*));
        b.world.set_object(bot, "MoveGoal", b.loose("route+1268") ? b.object("goal") : nullptr);
        std::vector<uint8_t> parms(size_t(fn->props_size) + 16, 0);
        b.vm.call(bot, fn, parms.data(), true);
        std::memcpy(&b.loose("ret"), parms.data() + fn->return_prop->offset, 4);
        b.world.set_object(bot, "MoveGoal", nullptr);  // both fields were the input
        array_resize(object_array(b.world, bot, "RouteCache"), 0, sizeof(Object*));
    };
});
}  // namespace
