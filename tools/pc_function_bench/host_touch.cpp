// Which actors touch. The file is included, not linked, to reach its local functions.
#include "core/actor_collision.cpp"

#include "host.h"
#include "core/me_rigid_body.h"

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
const pcbench::Register radial("radial_impulse", [](Bench& b) {
    return [&b] {
        const auto vec = [&](const char* key) {
            const std::string k(key);
            return Vec3{b.number(k + "+0"), b.number(k + "+4"), b.number(k + "+8")};
        };
        const Vec3 origin = vec("origin"), given = me_radial_impulse(origin, b.number("radius"), b.number("strength"), b.loose("falloff") == 1, vec("centre"));
        b.number("event.x") = given.x;
        b.number("event.y") = given.y;
        b.number("event.z") = given.z;
    };
});
}  // namespace
