// Which body of a pawn a sweep can meet. The rules are private to the file.
// The case answers the ray of the sight.
#include "core/me_trace.h"
namespace amr::me_trace {
bool ray_of_the_case(World&, Object* source, Vec3 from, Vec3 to, uint32_t flags, SweepHit& hit);
}
#define world_or_mover_ray ray_of_the_case
#include "core/actor_collision.cpp"
#undef world_or_mover_ray
#include "host.h"

using namespace amr;
using pcbench::Bench;

namespace {
const pcbench::Register seen("should_trace", [](Bench& b) {
    auto* pawn = b.object("self");
    auto* wide = b.object("wide");
    Object* sources[] = {nullptr, b.object("other"), b.object("plain"), b.object("guard"), b.object("faith")};
    return [&b, pawn, wide, sources] {
        auto* source = sources[b.loose("source") - 1];
        const uint32_t flags = b.loose("flags");
        // The callers leave out a pawn without the flag of pawns before they look at his bodies.
        const bool pawns = (flags & 1) || traced_as_other(pawn, collision_class(pawn->cls), flags);
        const bool second = object_prop(pawn, ActorCylinder) == wide;
        b.loose("ret") = pawns && (!second || second_cylinder(pawn, source, false).valid());
    };
});
// Which volumes stop whom.
const pcbench::Register volume("volume_trace", [](pcbench::Bench& b) {
    auto* volume = b.object("self");
    auto* source = b.objects.count("source") ? b.object("source") : nullptr;
    return [&b, volume, source] {
        b.loose("ret") = td_volume_allows_trace(collision_class(volume->cls), volume, source, b.loose("flags"));
    };
});
// Which volumes stop a policeman.
const pcbench::Register ai_volume("ai_volume", [](pcbench::Bench& b) {
    return [&b] {
        CollisionClass cls{};
        cls.types[TdAIPawnBlocking] = true;
        b.loose("ret") = !td_volume_allows_trace(cls, nullptr, b.object("pawn"), 0);
    };
});
// What a script sees around a place: the four actors that the octree gives, in its order.
const pcbench::Register visible("visible_colliding", [](Bench& b) {
    return [&b] {
        b.loose("seen") = b.loose("rays") = 0;
        auto& w = b.world;
        const Vec3 from = b.loose("given") ? Vec3{b.number("from+0"), b.number("from+4"), b.number("from+8")}
                                           : w.get_vec(b.object("self"), "Location");
        const Class* base = b.loose("base") ? b.object("a0")->cls : nullptr;
        uint32_t n = 0;
        for (const char* label : {"self", "a0", "a1", "a2"}) {
            if (colliding_actor_in_sight(w, b.object("self"), b.object(label), base, from, b.loose("hidden")))
                b.loose("seen" + std::to_string(b.loose("seen")++)) = n;
            ++n;
        }
    };
});
}  // namespace

bool amr::me_trace::ray_of_the_case(World&, Object*, Vec3 from, Vec3 to, uint32_t flags, SweepHit& hit) {
    auto& b = *pcbench::current;
    const auto n = std::to_string(b.loose("rays")++);
    const float at[] = {from.x, from.y, from.z, to.x, to.y, to.z};
    for (int k = 0; k < 6; ++k) b.number("ray" + n + "+" + std::to_string(4 * k)) = at[k];
    b.loose("flags") = flags;
    const char* things[] = {nullptr, "wall", "a0", "a1", "a2"};
    const char* thing = things[b.loose("wall" + n)];
    hit.actor = thing ? b.object(thing) : nullptr;
    return thing != nullptr;
}
