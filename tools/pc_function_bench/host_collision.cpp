// Which body of a pawn a sweep can meet. The rules are private to the file.
#include "core/actor_collision.cpp"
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
// Which actor stops which.
const pcbench::Register blocked_by("blocked_by", [](pcbench::Bench& b) {
    std::vector<Object*> who;
    for (const auto* name : {"door", "crate", "she", "wall", "air", "mind", "shot", "fence", "gate", "car"}) who.push_back(b.object(name));
    return [&b, who, part = b.object("part")] {
        b.loose("ret") = blocks_source(who[b.loose("one")], who[b.loose("two")], b.loose("solid") ? part : nullptr);
    };
});
// A box swept against the cylinder of a pawn.
const pcbench::Register cylinder_sweep("cylinder_sweep", [](pcbench::Bench& b) {
    return [&b, self = b.object("self")] {
        const auto at = [&](const char* name, int n) -> float& { return b.number(std::string(name) + "+" + std::to_string(n)); };
        const auto vector = [&](const char* name, int n = 0) { return Vec3{at(name, n), at(name, n + 4), at(name, n + 8)}; };
        ActorShape shape;
        shape.kind = ActorShape::Kind::Cylinder;
        shape.component = self;
        const auto place = apt::property(self, "LocalToWorld");
        std::memcpy(&shape.location, place.data + 48, sizeof shape.location);
        const float r = b.world.get_float(self, "CollisionRadius");
        shape.half_extent = {r, r, b.world.get_float(self, "CollisionHeight")};
        CollisionHit hit{};
        const bool met = sweep_cylinder_component(shape, vector("from"), vector("to"), vector("box"), &hit);
        b.loose("ret") = !met;
        const float out[] = {hit.location.x, hit.location.y, hit.location.z, hit.normal.x, hit.normal.y, hit.normal.z, hit.time};
        for (int n = 0; n < 7; ++n) at("hit", 8 + 4 * n) = met ? out[n] : 0.f;
    };
});
const pcbench::Register actor_place("actor_place", [](pcbench::Bench& b) {
    return [&b, self = b.object("self")] {
        float matrix[16], scale[3];
        collision_actor_transform(self, matrix, scale, true);
        for (int n = 0; n < 16; ++n) b.number("place+" + std::to_string(4 * n)) = matrix[n] * (n < 12 ? scale[n / 4] : 1.f);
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
}  // namespace
