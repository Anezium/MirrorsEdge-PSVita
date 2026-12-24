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
// Which volumes stop a policeman.
const pcbench::Register ai_volume("ai_volume", [](pcbench::Bench& b) {
    return [&b] {
        CollisionClass cls{};
        cls.types[TdAIPawnBlocking] = true;
        b.loose("ret") = !td_volume_allows_trace(cls, nullptr, b.object("pawn"), 0);
    };
});
// The kind of collision of an actor. Ours also marks him for a network game, which the PC leaves to its caller.
const pcbench::Register type("collision_type", [](pcbench::Bench& b) {
    return [&b] {
        auto* actor = b.object("self");
        const bool dirty = b.world.get_bool(actor, "bNetDirty");
        set_collision_type(b.world, actor, uint8_t(b.loose("type")));
        b.world.set_bool(actor, "bNetDirty", dirty);
    };
});
}  // namespace
