// What a guard sees. The rays are answered by the case: the file is included with another name for the call,
// and a random draw is one half.
#include "core/actor_collision.h"
#include "core/me_trace.h"
#include "core/vm.h"

namespace amr::me_trace {
bool answered_ray(Object* source, Vec3 from, Vec3 to, uint32_t flags, SweepHit& hit, const Object* target);
}
namespace amr { inline uint32_t half_draw() { return 0x80000000u; } }
#define core_natives_random_draw half_draw
#define world_ray answered_ray
#include "core/me_ai.cpp"
#undef world_ray
#undef core_natives_random_draw
#include "host.h"

using namespace amr;
using pcbench::Bench;

namespace {
Bench* bench = nullptr;

const pcbench::Register sight("sight", [](Bench& b) {
    bench = &b;
    return [&b] {
        b.loose("rays") = 0;
        auto &w = b.world;
        const Vec3 from{b.number("from+0"), b.number("from+4"), b.number("from+8")};
        b.loose("ret") = can_see_player(w, b.object("self"), b.object("manager"), b.object("player"), from);
    };
});
}  // namespace

bool amr::me_trace::answered_ray(Object*, Vec3 from, Vec3 to, uint32_t flags, SweepHit&, const Object*) {
    const auto n = std::to_string(bench->loose("rays")++);
    const float at[] = {from.x, from.y, from.z, to.x, to.y, to.z};
    for (int k = 0; k < 6; ++k) bench->number("ray" + n + "+" + std::to_string(4 * k)) = at[k];
    bench->loose("flags") = flags;
    return bench->loose("wall" + n) != 0;
}
