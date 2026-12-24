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
// Which volumes stop a policeman.
const pcbench::Register ai_volume("ai_volume", [](pcbench::Bench& b) {
    return [&b] {
        CollisionClass cls{};
        cls.types[TdAIPawnBlocking] = true;
        b.loose("ret") = !td_volume_allows_trace(cls, nullptr, b.object("pawn"), 0);
    };
});
// A volume with a box around his place, or far from it.
const pcbench::Register around("volume_around", [](pcbench::Bench& b) {
    auto* volume = b.object("self");
    auto* source = b.objects.count("source") ? b.object("source") : nullptr;
    return [&b, volume, source] {
        ActorShape box;
        box.kind = ActorShape::Kind::Box;
        box.half_extent = {10, 10, 10};
        if (source) box.location = b.world.get_vec(source, "Location");
        if (!b.loose("say.inside")) box.location.x += 100;
        g_volume_shapes[volume].shape = box;
        b.loose("ret") = td_volume_allows_trace(collision_class(volume->cls), volume, source, b.loose("flags"));
    };
});
}  // namespace
