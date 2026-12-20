#pragma once

#include "actor_collision.h"
#include "movement.h"

namespace amr::me_trace {

inline bool world_ray(Object* source, Vec3 from, Vec3 to, uint32_t flags, SweepHit& hit) {
    auto* geometry = collision_world();
    if (!geometry) return false;
    ActorLineTrace policy{source, ActorTraceTargets::World};
    policy.flags = flags;
    policy.complex = (flags & 0x20000) != 0;
    auto query = policy.geometry_query();
    const auto filter = blocking_volume_trace_filter(source, flags);
    query.filter = &filter;
    return geometry->line_trace(from, to, {}, &hit, nullptr, -2.f, false, SweepContact::Any, &query);
}

inline bool movement_hit(World& w, Object* pawn, Vec3 start, Vec3 end, Vec3 extent,
                         uint32_t flags, SweepHit& hit, bool simple_box = false) {
    ActorLineTrace policy{pawn, ActorTraceTargets::Blocking};
    policy.flags = flags;
    auto query = policy.geometry_query();
    query.simple_box = simple_box && !(flags & 0x20100u);
    query.material = true;
    const auto filter = blocking_volume_trace_filter(pawn, flags);
    query.filter = &filter;
    bool found = collision_world()->line_trace(start, end, extent, &hit, nullptr, -2.f,
                                               false, SweepContact::Any, &query);
    SweepHit actor;
    if (actor_trace(w, pawn, start, end, extent, true, &actor, &policy) &&
        (!found || actor.time < hit.time)) {
        hit = actor;
        found = true;
    }
    // Two-sided ALC3 rays retain the triangle's winding. TdMove needs
    // the contact facing the cast origin (the vent and rail have opposite
    // winding to their walkable side).
    if (found && hit.normal.x * (end.x - start.x) + hit.normal.y * (end.y - start.y) +
                 hit.normal.z * (end.z - start.z) > 0.f)
        hit.normal = {-hit.normal.x, -hit.normal.y, -hit.normal.z};
    return found;
}

}  // namespace amr::me_trace
