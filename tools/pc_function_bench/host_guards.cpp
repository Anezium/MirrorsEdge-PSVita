// The guards: functions of ours that no script calls.
#include "core/me_ai.h"
#include "core/me_navigation.h"
#include "core/me_path_fields.h"
#include "host.h"

using namespace amr;
using pcbench::Bench;

namespace {
const pcbench::Register distance("route_distance", [](Bench& b) {
    return [&b] {
        // Ours also does what the caller does with the answer.
        auto* self = b.object("self");
        const float before = b.world.get_float(self, "fCurrentRouteDistance");
        me_update_route_distance(b.world, self);
        b.number("ret") = b.world.get_float(self, "fCurrentRouteDistance");
        b.world.set_float(self, "fCurrentRouteDistance", before);
    };
});

const pcbench::Register flags("move_flags", [](Bench& b) {
    return [&b] { b.loose("ret") = uint32_t(path::capabilities(b.world, b.object("self"))); };
});

const pcbench::Register anchor("set_anchor", [](Bench& b) {
    return [&b] { me_set_bot_anchor(b.world, b.object("self"), b.object("node")); };
});
}  // namespace
