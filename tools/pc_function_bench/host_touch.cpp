// Which actors touch. The file is included, not linked, to reach its local functions.
#include "core/actor_collision.cpp"

#include "host.h"

using namespace amr;
using pcbench::Bench;

namespace {
const pcbench::Register touch("touch", [](Bench& b) {
    return [&b] {
        auto &self = *b.object("self"), &other = *b.object("other");
        b.loose("ret") = b.world.get_bool(&other, "bCollideActors") && !is_based_on(&self, &other) && !is_based_on(&other, &self) &&
                         bodies_touch(b.world, actor_shape(b.world, &self), touch_shape(b.world, &other));
    };
});
}  // namespace
