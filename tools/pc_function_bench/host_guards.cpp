// The guards: functions of ours that no script calls.
#include "core/me_ai.h"
#include "core/me_path_fields.h"
#include "host.h"

using namespace amr;
using pcbench::Bench;

namespace {
const pcbench::Register distance("route_distance", [](Bench& b) {
    return [&b] {
        me_update_route_distance(b.world, b.object("self"));
        b.number("ret") = b.world.get_float(b.object("self"), "fCurrentRouteDistance");
    };
});

const pcbench::Register flags("move_flags", [](Bench& b) {
    return [&b] { b.loose("ret") = uint32_t(path::capabilities(b.world, b.object("self"))); };
});
}  // namespace
