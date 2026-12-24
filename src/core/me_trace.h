#pragma once

#include <cmath>

#include "actor_collision.h"
#include "movement.h"

namespace amr::me_trace {

// One can_walk_to call, one pawn and a fixed blocking trace policy.
// Discard before any script callback or real movement.
class WalkBlockers {
    struct Candidate {
        Object* actor;
        ActorShape shape;
    };
    std::vector<Candidate> actors_;
    bool ready_ = false;

public:
    bool trace(World& world, Object* pawn, Vec3 start, Vec3 end, Vec3 extent,
               const ActorLineTrace& policy, CollisionHit* hit);
};

inline bool world_ray(Object* source, Vec3 from, Vec3 to, uint32_t flags, SweepHit& hit,
                      const Object* sight_target = nullptr) {
    auto* geometry = collision_world();
    if (!geometry) return false;
    ActorLineTrace policy{source, ActorTraceTargets::World};
    policy.flags = flags;
    policy.complex = (flags & 0x20000) != 0;
    auto query = policy.geometry_query();
    const auto filter = blocking_volume_trace_filter(source, flags);
    query.filter = &filter;
    if (sight_target) return geometry->ray_blocked(from,to,&query,source,RayPurpose::Sight,sight_target);
    return geometry->line_trace(from, to, {}, &hit, nullptr, -2.f, false, SweepContact::Any, &query);
}

// The same ray, and the doors, lifts and other movers. The nearest of the two.
inline bool world_or_mover_ray(World& w, Object* source, Vec3 from, Vec3 to, uint32_t flags, SweepHit& hit) {
    bool found = world_ray(source, from, to, flags, hit);
    ActorLineTrace policy{source, ActorTraceTargets::World};
    policy.flags = flags;
    SweepHit mover;
    if (actor_trace(w, source, from, to, {}, false, &mover, &policy) && (!found || mover.time <= hit.time)) {
        hit = mover;
        found = true;
    }
    return found;
}

// The same ray for a caller that only asks whether the world is in the way.
// Rays between which nothing moves can share a batch.
inline bool world_blocks(Object* source, Vec3 from, Vec3 to, uint32_t flags, RayPurpose purpose,
                         uint64_t batch = 0) {
    auto* geometry = collision_world();
    if (!geometry) return false;
    ActorLineTrace policy{source, ActorTraceTargets::World};
    policy.flags = flags;
    policy.complex = (flags & 0x20000) != 0;
    auto query = policy.geometry_query();
    const auto filter = blocking_volume_trace_filter(source, flags);
    query.filter = &filter;
    query.sweep_batch = batch;
    query.nearby_movers = batch != 0;
    return geometry->ray_blocked(from, to, &query, source, purpose);
}

// GOG component LineCheck returns a pulled-back time and location.
// Cooked collision supplies the geometric contact. Apply the component
// calculation before comparing it with actor hits, never to actor results.
inline void component_contact(SweepHit& hit, Vec3 start, Vec3 end, Vec3 extent) {
    using X = long double;
    const Vec3 delta{end.x-start.x, end.y-start.y, end.z-start.z};
    float pullback;
    const bool bsp = hit.source == CollisionSource::Bsp;
    const bool bsp_ray = bsp && extent.x == 0.f && extent.y == 0.f && extent.z == 0.f;
    if (delta.x == 0.f && delta.y == 0.f && delta.z == 0.f) return;
    if (hit.source == CollisionSource::Convex || hit.source == CollisionSource::Box ||
        hit.source == CollisionSource::Sphere || hit.source == CollisionSource::Brush || bsp) {
        // 00DBB00E, 00F0DC28 and 00F0C8E4 (BSP extent).
        const X x = X(end.x)-start.x, y = X(end.y)-start.y, z = X(end.z)-start.z;
        const X q = bsp || hit.source == CollisionSource::Brush ? (z*z+y*y)+x*x : (x*x+z*z)+y*y;
        const float inv = 1.f/float(std::sqrt(q));
        const float low = inv*.1f;
        const float value = .1f >= low ? .1f : low;
        pullback = bsp_ray ? float(.5L/std::sqrt(q)) : (inv >= value ? value : inv);
    } else if (hit.source == CollisionSource::StaticMesh) {
        // 00DBB52B..00DBB5FC, kDOP.
        const X x = delta.x, y = delta.y, z = delta.z;
        const X distance = std::sqrt((z*z+y*y)+x*x);
        const X low = .1f/distance;
        const float high = float(4.f/distance);
        const float value = .1f >= low ? .1f : float(low);
        pullback = high >= value ? value : high;
    } else return;
    const float t = hit.time-pullback;
    const float location_time = t >= 0.f ? (1.f >= t ? t : 1.f) : 0.f;
    // UModel::LineCheck stores raw ray time at 00F0C58F. Only the
    // position uses the half-unit offset (00F0C594..00F0C615).
    if (!bsp_ray) hit.time = location_time;
    hit.location = {start.x+delta.x*location_time, start.y+delta.y*location_time, start.z+delta.z*location_time};
}

inline bool movement_hit(World& w, Object* pawn, Vec3 start, Vec3 end, Vec3 extent,
                         uint32_t flags, SweepHit& hit, bool simple_box = false, bool component_time = false,
                         SweepContact contact = SweepContact::Any, uint64_t batch = 0,
                         WalkBlockers* blockers = nullptr, bool nearby_movers = false) {
    ActorLineTrace policy{pawn, ActorTraceTargets::Blocking};
    policy.flags = flags;
    policy.skip_pawns = !(flags & kTracePawns);
    policy.complex = (flags & 0x20000u) != 0;
    auto query = policy.geometry_query();
    query.sweep_batch = batch;
    query.nearby_movers = nearby_movers;
    query.simple_box = simple_box && !(flags & 0x20100u);
    query.simple_line = component_time && !(flags & 0x20100u);
    query.material = true;
    const auto filter = blocking_volume_trace_filter(pawn, flags);
    query.filter = &filter;
    // UWorld::MoveActor and a line check run the same LineCheck of each component: a trace that stands for a move
    // must not stop at the inner side of a hull either.
    bool found = collision_world()->line_trace(start, end, extent, &hit, nullptr, -2.f,
                                               contact == SweepContact::Blocking, contact, &query);
    if (found && component_time) component_contact(hit, start, end, extent);
    SweepHit actor;
    const bool blocked = blockers ? blockers->trace(w, pawn, start, end, extent, policy, &actor)
                                  : actor_trace(w, pawn, start, end, extent, true, &actor, &policy);
    if (blocked && (!found || actor.time < hit.time)) {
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
