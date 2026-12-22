#include "frame_timers.h"
#include "me_navigation.h"
#include "me_path_fields.h"

#include "actor_collision.h"
#include "linker.h"
#include "movement.h"
#include "me_trace.h"
#include "natives_engine.h"
#include "particle_source.h"
#include "world.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <cstdint>
#include <unordered_map>

namespace amr {
namespace {
// A package can omit an intra-level next reference where a streamed chain
// was stripped (Edge_p). The v536 ULevel footer preserves the first and last
// nodes even then. Its last array contains the cross-level actor references.
Object* level_list_start(Object* level, const std::vector<Object*>& starts,
                         const std::unordered_set<Object*>& nodes) {
    auto& pkg = *level->package;
    if (level->export_index < 0 || size_t(level->export_index) >= pkg.exports().size()) return nullptr;
    const auto& ex = pkg.exports()[level->export_index];
    if (ex.serial_size < 20 || ex.serial_offset < 0) return nullptr;
    const size_t words = std::min(size_t(ex.serial_size / 4), 5 + pkg.exports().size());
    std::vector<uint8_t> footer(words * 4);
    if (!pkg.read_range(uint64_t(ex.serial_offset) + ex.serial_size - footer.size(),
                        footer.data(), footer.size())) return nullptr;
    for (size_t count = 0; count <= words - 5; ++count) {
        Reader r(footer.data() + (words - 5 - count) * 4, 20, false);
        const int32_t first = r.i32(), last = r.i32();
        r.skip(8);  // cover list endpoints
        if (r.i32() != int32_t(count) || first <= 0 || last <= 0) continue;
        for (auto* start : starts) {
            if (start->export_index + 1 != first) continue;
            for (auto* end : nodes)
                if (end->export_index + 1 == last) return start;
        }
    }
    return nullptr;
}

// A path between two streamed parts of a level is cooked with an empty end
// and the identifier of the node it leads to. PC 00B844B0 fills these ends
// when a part arrives; 00EB5DC0 collects them, only on the marked nodes.
using Guid = std::array<uint32_t, 4>;
struct GuidHash {
    size_t operator()(const Guid& id) const { return id[0] ^ id[1] * 31u ^ id[2] * 131u ^ id[3] * 1031u; }
};

struct CrossingFields {
    explicit CrossingFields(Object* o)
        : type(o ? o->cls : nullptr), crosses(type, "bHasCrossLevelPaths"), next(type, "nextNavigationPoint"),
          links(apt::find_property(type, "PathList")), id(apt::find_property(type, "NavGuid")) {}

    Class* type;
    path::Field crosses, next;
    const Property *links, *id;
};

template<class Visit>
void each_node(World& w, Visit visit) {
    path::Rows<CrossingFields> rows(false);
    for (auto* node = w.get_object(w.world_info(), "NavigationPointList"); node;) {
        const auto& row = rows(node);
        visit(node, row);
        node = row.next.link(w, node);
    }
}

// Visit the end of every path of the marked nodes that has an identifier.
template<class Visit>
void each_crossing(World& w, Visit visit) {
    each_node(w, [&](Object* node, const CrossingFields& row) {
        if (!row.links || !node->props || !row.crosses.flag(w, node)) return;
        const apt::Value list{row.links, node->props + row.links->offset};
        for (int i = 0, n = list.array().num; i < n; ++i) {
            auto* spec = list.element(i).object();
            if (!spec || !spec->props) continue;
            const auto* end = apt::find_property(spec->cls, "End");
            const auto* type = end ? prop_struct_type(end) : nullptr;
            const auto* nav = apt::find_property(type, "Nav");
            const auto* key = apt::find_property(type, "Guid");
            if (!nav || !key) continue;
            Guid id;
            std::memcpy(id.data(), spec->props + end->offset + key->offset, sizeof id);
            if (id != Guid{}) visit(spec->props + end->offset + nav->offset, id);
        }
    });
}

void link_crossings(World& w) {
    std::unordered_map<Guid, std::vector<uint8_t*>, GuidHash> open;
    each_crossing(w, [&](uint8_t* nav, const Guid& id) {
        Object* target;
        std::memcpy(&target, nav, sizeof target);
        if (!target) open[id].push_back(nav);
    });
    if (open.empty()) return;
    each_node(w, [&](Object* node, const CrossingFields& row) {
        if (!row.id || !node->props) return;
        Guid id;
        std::memcpy(id.data(), node->props + row.id->offset, sizeof id);
        const auto found = open.find(id);
        if (found == open.end()) return;
        for (auto* nav : found->second) std::memcpy(nav, &node, sizeof node);
        open.erase(found);
    });
}

// 00FA4E70. A controller drops its anchor and its whole route when one of
// their nodes leaves, and its script goes on as if the move had ended.
void forget_nodes(World& w, Object* bot, const std::unordered_set<Object*>& removed) {
    auto gone = [&](Object* o) { return o && removed.count(o); };
    auto* pawn = w.get_object(bot, "Pawn");
    if (pawn && w.is_live(pawn)) {
        if (gone(w.get_object(pawn, "Anchor"))) me_set_bot_anchor(w, pawn, nullptr);
        if (gone(w.get_object(pawn, "LastAnchor"))) w.set_object(pawn, "LastAnchor", nullptr);
    }
    bool stop = false;
    if (const auto* p = apt::find_property(bot->cls, "RouteCache"); p && bot->props) {
        auto& route = *reinterpret_cast<ScriptArray*>(bot->props + p->offset);
        for (int i = 0; i < route.num && !stop; ++i) stop = gone(static_cast<Object**>(route.data)[i]);
        if (stop) array_resize(route, 0, sizeof(Object*));
    }
    if (gone(w.get_object(bot, "MoveTarget"))) {
        w.set_object(bot, "MoveTarget", nullptr);
        stop = true;
    }
    for (const char* field : {"CurrentPath", "NextRoutePath"})
        if (auto* spec = w.get_object(bot, field); gone(spec) || (spec && gone(w.get_object(spec, "Start"))))
            w.set_object(bot, field, nullptr);
    if (stop) const_cast<Vm&>(w.vm()).state_of(bot).clear_latent();
}
}  // namespace

void me_link_navigation(World& w, Object* level, const std::vector<Object*>& actors) {
    if (!level || !level->package || !level->package->summary().is_me()) return;
    auto* nav = w.linker().find_class("Engine.NavigationPoint");
    if (!nav || !w.world_info()) return;
    std::unordered_set<Object*> nodes, incoming;
    for (auto* a : actors) {
        if (!a || a->outer != level || !a->is_a(nav) || !w.is_live(a)) continue;
        nodes.insert(a);
        if (auto* next = w.get_object(a, "nextNavigationPoint")) incoming.insert(next);
    }
    if (nodes.empty()) return;
    std::vector<Object*> starts;
    for (auto* a : actors)
        if (nodes.count(a) && !incoming.count(a)) starts.push_back(a);
    if (starts.empty()) return;
    if (starts.size() > 1) {
        auto* head = level_list_start(level, starts, nodes);
        auto first = std::find(starts.begin(), starts.end(), head);
        if (first != starts.end()) std::iter_swap(starts.begin(), first);
    }

    // PC 00B82C80 prepends each new level. Preserve the cooked links inside
    // a level, including the order consumed by the AI manager's rolling scan.
    auto* old = w.get_object(w.world_info(), "NavigationPointList");
    // A streaming notification can also append non-navigation actors
    // to an already mounted level. Never prepend its list twice.
    for (auto* p = old; p; p = w.get_object(p, "nextNavigationPoint"))
        if (p->outer == level) return;
    Object* tail = nullptr;
    for (auto* start : starts) {
        if (!nodes.count(start)) continue;
        if (tail) w.set_object(tail, "nextNavigationPoint", start);
        for (auto* p = start; nodes.erase(p); p = w.get_object(p, "nextNavigationPoint")) tail = p;
    }
    if (tail) {
        w.set_object(tail, "nextNavigationPoint", old);
        w.set_object(w.world_info(), "NavigationPointList", starts.front());
        link_crossings(w);
    }
}

void me_unlink_navigation(World& w, const std::unordered_set<Object*>& removed) {
    if (!w.world_info() || removed.empty()) return;
    const auto* controller = w.linker().find_class("Engine.Controller");
    for (auto* a : w.actors())
        if (a && !removed.count(a) && controller && a->is_a(controller) && w.is_live(a)) forget_nodes(w, a, removed);
    each_crossing(w, [&](uint8_t* nav, const Guid&) {
        Object* target;
        std::memcpy(&target, nav, sizeof target);
        if (!target || !removed.count(target)) return;
        target = nullptr;
        std::memcpy(nav, &target, sizeof target);
    });
    // 00B82D20. Unlink before VM reference cleanup would cut the chain
    // shared by the remaining levels. A batch can span several levels.
    auto* owner = w.world_info();
    const char* field = "NavigationPointList";
    for (auto* p = w.get_object(owner, field); p;) {
        auto* next = w.get_object(p, "nextNavigationPoint");
        if (removed.count(p)) {
            w.set_object(owner, field, next);
        } else {
            owner = p;
            field = "nextNavigationPoint";
        }
        p = next;
    }
}

// TdBotPawn::SetAnchor (01232810) saves the full network id before the
// engine updates ownership (00F2E0D0). A release preserves the last valid
// point for the next search and does not move either actor.
void me_set_bot_anchor(World& w, Object* pawn, Object* node) {
    const float now = w.get_float(w.world_info(), "TimeSeconds");
    auto* old = w.get_object(pawn, "Anchor");
    if (old && w.get_object(old, "AnchoredPawn") == pawn) {
        w.set_object(old, "AnchoredPawn", nullptr);
        w.set_float(old, "LastAnchoredPawnTime", now);
    }
    w.set_object(pawn, "Anchor", node);
    if (!node) return;
    if (auto* p = w.prop_of(pawn, "LastAnchorNetworkId"); p && p->pk == PropKind::Int) {
        const auto id = apt::property(node, "NetworkID").as<int32_t>(PropKind::Int);
        std::memcpy(pawn->props + p->offset, &id, sizeof id);
    }
    w.set_object(pawn, "LastAnchor", node);
    w.set_float(pawn, "LastValidAnchorTime", now);
    w.set_object(node, "AnchoredPawn", pawn);
}

namespace {
float dot(Vec3 a, Vec3 b) { return a.x*b.x + a.y*b.y + a.z*b.z; }
Vec3 minus(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 along(Vec3 from, Vec3 dir, float t) { return {from.x + dir.x*t, from.y + dir.y*t, from.z + dir.z*t}; }

// ANavigationPoint::IsUsableAnchorFor and its overrides: never a checkpoint,
// a cover link, a teleporter or a crowd node, a move node only if skippable.
bool never_anchor(Object* o) {
    for (const char* cls : {"TdCheckpoint", "TdPlaceableCheckpoint", "CoverLink", "Teleporter", "TdCrowdPathNode"})
        if (apt::is_a(o, cls)) return true;
    return false;
}

struct AnchorFields : path::Nearby {
    explicit AnchorFields(Object* o) : Nearby(o), never(o && never_anchor(o)), move(o && apt::is_a(o, "TdMoveNode")) {}
    bool never, move;
    path::Field skippable{type, "bIsSkippable"};
    path::Field flying{type, "bFlyingPreferred"};
    path::Field source_only{type, "bSourceOnly"};
    path::Field make_source{type, "bMakeSourceOnly"};
    path::Field special{type, "bSpecialMove"};
    const Property* links = apt::find_property(type, "PathList");

    apt::Value paths(Object* node) const {
        if (!type) return apt::property(node, "PathList");
        return {links, links && node->props ? node->props + links->offset : nullptr};
    }
};

struct Near {
    Object* node;
    const AnchorFields* row;
    Vec3 at;
    float distance_sq;
};

// The nodes of the navigation octree (00EC3340) around a pawn. A link can
// reach him from a node that far away: paths are at most 1200 units long.
struct Octree {
    World& w;
    Object* pawn;
    Vec3 at, half;
    path::Rows<AnchorFields> rows{me_path_slow};
    path::Rows<path::SpecFields> specs{me_path_slow};
    std::vector<Near> near;

    Octree(World& world, Object* who, Vec3 loc)
        : w(world), pawn(who), at(loc), half(actor_shape(world, who).half_extent) {
        for (auto* node = w.get_object(w.world_info(), "NavigationPointList"); node;) {
            const auto& row = rows(node);
            const Vec3 to = row.position.location(w, node), d = minus(to, at);
            const float d2 = dot(d, d);
            if (d2 <= 1300.f * 1300.f && w.is_live(node)) near.push_back({node, &row, to, d2});
            node = row.next.link(w, node);
        }
    }

    // 00EAEC30, and 01239F60 for a move node.
    bool usable(Object* node, const AnchorFields& row) const {
        if (row.type ? row.never : never_anchor(node)) return false;
        if (row.type ? row.move : apt::is_a(node, "TdMoveNode")) return row.skippable.flag(w, node);
        return !row.blocked.flag(w, node) && (!row.flying.flag(w, node) || w.get_bool(pawn, "bCanFly"));
    }
    bool from_here(Object* node, const AnchorFields& row, bool start) const {
        return start ? !row.destination_only.flag(w, node)
                     : !row.source_only.flag(w, node) && !row.make_source.flag(w, node);
    }

    // A link enters the octree with a box as wide as itself (00FA1520), once
    // for both directions, unless its two ends touch. The exact test is
    // 00FA0820: the pawn against the slab along the line.
    template<class Visit>
    void links(Visit visit) {
        for (size_t i = 0; i < near.size(); ++i) {
            const auto from = near[i];
            const auto list = from.row->paths(from.node);
            for (int k = 0, count = list.array().num; k < count; ++k) {
                auto* spec = list.element(k).object();
                if (!spec) continue;
                const auto& edge = specs(spec);
                const float radius = float(edge.radius.number(w, spec));
                const int cooked = edge.distance.number(w, spec);
                const float reach = float(cooked) + 2.f * (radius + half.x) + half.z;
                if (from.distance_sq > reach * reach || !edge.octree.flag(w, spec)) continue;
                auto* to = edge.target(spec);
                if (!to || to->outer != from.node->outer) continue;
                const Vec3 end = rows(to).position.location(w, to), way = minus(end, from.at);
                const Vec3 a = actor_shape(w, from.node).half_extent, b = actor_shape(w, to).half_extent;
                const float length = std::sqrt(dot(way, way));
                if (!(length > a.x + b.x)) continue;
                const Vec3 dir{way.x / length, way.y / length, way.z / length};
                const float side_x = std::fabs(dir.y * radius), side_y = std::fabs(dir.x * radius);
                const float height = 2.f * edge.height.number(w, spec);
                const auto apart = [](float lo, float hi, float c, float h) { return lo > c + h || c - h > hi; };
                if (apart(std::min(from.at.x, end.x) - side_x, std::max(from.at.x, end.x) + side_x, at.x, half.x) ||
                    apart(std::min(from.at.y, end.y) - side_y, std::max(from.at.y, end.y) + side_y, at.y, half.y) ||
                    apart(std::min(from.at.z - a.z, end.z - b.z),
                          std::max(from.at.z - a.z, end.z - b.z) + height, at.z, half.z)) continue;
                const float t = dot(minus(at, from.at), dir);
                const Vec3 foot = along(from.at, dir, t);
                const float part = cooked ? t * t / (float(cooked) * float(cooked)) : 0.f;
                const float floor_z = foot.z - (a.z + part * (b.z - a.z));
                const float x = at.x - foot.x, y = at.y - foot.y, room = radius + half.x;
                if (apart(floor_z, floor_z + height, at.z, half.z) || x*x + y*y > room * room) continue;
                if (auto* back = path::reach_spec(to, from.node); back && specs(back).octree.flag(w, back)) {
                    size_t first = 0;
                    while (first < near.size() && near[first].node != to) ++first;
                    if (first < i) continue;  // the other direction holds the place
                }
                if (visit(from, spec, edge, to, end, foot)) return;
            }
        }
    }
};

bool clear_ray(Object* pawn, Vec3 from, Vec3 to) {
    auto* geometry = collision_world();
    if (!geometry) return false;
    ActorLineTrace policy{pawn, ActorTraceTargets::World};
    policy.flags = 0x2286;
    auto query = policy.geometry_query();
    const auto filter = blocking_volume_trace_filter(pawn, policy.flags);
    query.filter = &filter;
    SweepHit hit;
    return !geometry->line_trace(from, to, {}, &hit, nullptr, -2.f, false, SweepContact::Any, &query);
}

bool clear_to_node(Object* pawn, Vec3 from, Vec3 to, float from_height, float to_height) {
    if (clear_ray(pawn, from, to)) return true;
    from.z += from_height;
    to.z += to_height;
    return clear_ray(pawn, from, to);
}

}  // namespace

// TdPathLimits::Contains (0122EC40). The brush and cylinder form a union.
// The vertical bounds include both endpoints. The circle excludes its rim.
bool me_inside_path_limits(World& w, Object* limits, Vec3 pos) {
    if (auto* volume = w.get_object(limits, "VolumeLimit"))
        if (volume_contains_point(w, volume, pos)) return true;
    const float radius = w.get_float(limits, "LimitRadius");
    if (!(radius > 0.f)) return false;
    const float height = w.get_float(limits, "LimitHeight");
    const auto at = w.get_vec(limits, "Location");
    if (height > 0.f && std::fabs(pos.z - at.z) > height) return false;
    const float dx = pos.x - at.x, dy = pos.y - at.y;
    return dx*dx + dy*dy < radius*radius;
}

// 011E91F0. Two rays, one along each side of the pawn.
bool me_bot_clear_way(World& w, Object* pawn, Vec3 to) {
    const Vec3 at = w.get_vec(pawn, "Location"), way = minus(to, at);
    const float length = std::sqrt(dot(way, way)), radius = actor_shape(w, pawn).half_extent.x;
    const float s = length > 1.e-4f ? radius / length : 0.f;
    const Vec3 side{way.y * s, -way.x * s, way.z * s};
    return clear_ray(pawn, minus(at, side), minus(to, side)) &&
           clear_ray(pawn, along(at, side, 1.f), along(to, side, 1.f));
}

// Part of 011ECF30: the nearest node of a route at the end of a link he
// stands on.
Object* me_node_on_link(World& w, Object* pawn, const std::vector<Object*>& route) {
    Object* found = nullptr;
    Octree tree(w, pawn, w.get_vec(pawn, "Location"));
    tree.links([&](const Near&, Object*, const path::SpecFields&, Object* to, Vec3, Vec3) {
        for (auto* node : route)
            if (node == to && !w.get_bool(node, "bNeedsVelocityToTrigger")) found = node;
        return found != nullptr;
    });
    return found;
}

// 00FB2340. The node of a place: the node he stands on, when he is slow, else
// the nearer end of a link he stands on, else the nearest node in sight. A
// sight line alone is insufficient to jump the actor across a gap, so
// acquisition changes only the anchor and never the pawn transform.
Object* me_nearby_node(World& w, Object* pawn, Vec3 loc, bool start, float* away) {
    Octree tree(w, pawn, loc);
    const auto v = w.get_vec(pawn, "Velocity");
    if (away) *away = 0.f;
    Object* best = nullptr;
    float closest = INFINITY;
    if (v.x*v.x + v.y*v.y <= 310.f * 310.f) {
        for (const auto& n : tree.near) {
            if (n.distance_sq >= closest) continue;
            const Vec3 d = minus(n.at, loc), size = actor_shape(w, n.node).half_extent;
            if (std::fabs(d.x) > size.x + tree.half.x || std::fabs(d.y) > size.y + tree.half.y ||
                std::fabs(d.z) > size.z + tree.half.z) continue;
            if (!tree.usable(n.node, *n.row) || !tree.from_here(n.node, *n.row, start)) continue;
            best = n.node;
            closest = n.distance_sq;
        }
        if (best) return best;
    }
    const int flags = path::capabilities(w, pawn), fall = path::fall_speed(w, pawn);
    tree.links([&](const Near& from, Object* spec, const path::SpecFields& edge, Object* to, Vec3 end, Vec3 foot) {
        const auto& row = tree.rows(to);
        if (row.special.flag(w, to) || row.destination_only.flag(w, to) ||
            edge.radius.number(w, spec) < int(tree.half.x) || edge.height.number(w, spec) < int(tree.half.z) ||
            (edge.flags.number(w, spec) & ~flags) || edge.landing.number(w, spec) > fall) return false;
        auto offer = [&](Object* node, const AnchorFields& fields, float d2) {
            if (!(closest > d2) || (start && !fields.paths(node).array().num) || !clear_ray(pawn, loc, foot)) return;
            best = node;
            closest = d2;
        };
        const Vec3 d = minus(end, loc);
        const float to_end = dot(d, d);
        if (std::fabs(from.at.z - loc.z) < 60.f && to_end > from.distance_sq && tree.usable(from.node, *from.row)) {
            auto* back = path::reach_spec(to, from.node);
            if (back && tree.specs(back).octree.flag(w, back)) {
                offer(from.node, *from.row, from.distance_sq);
                return false;
            }
        }
        if (std::fabs(d.z) < 60.f && closest > to_end && tree.usable(to, row)) offer(to, row, to_end);
        return false;
    });
    if (best) {
        if (away) *away = std::sqrt(closest);
        return best;
    }
    struct Candidate { const Near* point; int distance_sq; };
    std::array<Candidate, 32> nearest;
    size_t count = 0;
    for (const auto& n : tree.near) {
        if (!(n.distance_sq <= 1200.f * 1200.f) || !tree.usable(n.node, *n.row) ||
            !tree.from_here(n.node, *n.row, start)) continue;
        const auto dist = int(n.distance_sq);
        size_t i = count;
        while (i && dist < nearest[i - 1].distance_sq) {
            if (i < nearest.size()) nearest[i] = nearest[i - 1];
            --i;
        }
        if (i < nearest.size()) {
            nearest[i] = {&n, dist};
            if (count < nearest.size()) ++count;
        }
    }
    // 00FB0540 tries the centre ray, then a ray between the two tops.
    for (size_t i = 0; i < count; ++i) {
        const auto& n = *nearest[i].point;
        if (!clear_to_node(pawn, loc, n.at, tree.half.z, actor_shape(w, n.node).half_extent.z)) continue;
        if (away) *away = std::sqrt(n.distance_sq);
        return n.node;
    }
    return nullptr;
}

void me_find_bot_anchor(World& w, Object* controller) {
    auto* pawn = w.get_object(controller, "Pawn");
    if (!w.is_live(pawn)) return;
    me_set_bot_anchor(w, pawn, me_nearby_node(w, pawn, w.get_vec(pawn, "Location"), true));
}

namespace {
float planar_sq(Vec3 a, Vec3 b) {
    const float x = b.x - a.x, y = b.y - a.y;
    return x*x + y*y;
}

// Walking branch of pointReachable. Keep every sweep on a temporary
// position. A path query must not move the pawn, change Base, or fire Touch.
bool can_walk_to(World& w, Object* controller, Object* pawn, Vec3 goal) {
    perf::FrameTimer timer(&perf::FrameTimers::walk);
    const Vec3 size = actor_shape(w, pawn).half_extent;
    const float step = w.get_float(pawn, "MaxStepHeight");
    const float floor_z = w.get_float(pawn, "WalkableFloorZ");
    if (size.x <= 0.f || size.z <= 0.f || step <= 0.f) return false;
    Vec3 pos = w.get_vec(pawn, "Location");
    SweepHit hit;
    // No script or motion between these probes. A later call gets a new batch.
    me_trace::WalkBlockers blockers;
    const uint64_t batch = me_path_slow ? 0 : collision_world()->next_sweep_batch();
    auto sweep = [&](Vec3 to) {
        const bool blocked = me_trace::movement_hit(w, pawn, pos, to, size, 0x1020de, hit, false, false,
                                                    SweepContact::Any, batch, me_path_slow ? nullptr : &blockers);
        pos = blocked ? hit.location : to;
        return blocked;
    };
    auto vertical = [&](float dz) { return sweep({pos.x, pos.y, pos.z + dz}); };
    vertical(-(.5f * size.z + step + 4.f));
    float stride = size.x;
    for (int i = 0; i < 100; ++i) {
        const float xy2 = planar_sq(pos, goal);
        if (xy2 <= size.x*size.x && std::fabs(goal.z - pos.z) <= size.z) return true;
        if (xy2 < 100.f * 100.f) {
            auto* manager = w.get_object(controller, "AIManager");
            const auto peers = apt::property(manager, "AIControllers");
            for (int j = 0; j < peers.array().num; ++j) {
                auto* peer = peers.element(j).object();
                if (!peer || peer == controller || !w.get_bool(peer, "bIsImmobile")) continue;
                if (auto* other = w.get_object(peer, "Pawn"))
                    if (planar_sq(w.get_vec(other, "Location"), goal) < 50.f * 50.f) return true;
            }
        }
        if (xy2 <= .0001f) return false;
        const Vec3 start = pos;
        const bool last = xy2 < stride * stride;
        const float t = last ? 1.f : stride / std::sqrt(xy2);
        Vec3 next{pos.x + (goal.x-pos.x)*t, pos.y + (goal.y-pos.y)*t, pos.z};
        if (sweep(next)) {
            vertical(step);
            sweep({next.x, next.y, pos.z});
            if (!vertical(-step) || hit.normal.z < floor_z) {
                if (!vertical(-(step + 2.f)) || hit.normal.z < floor_z) return false;
            }
        } else if (!vertical(-(step + 2.f)) || hit.normal.z < floor_z) {
            if (!(stride > step)) return false;
            pos = start;
            stride = step;
            continue;
        }
        const float dz = start.z - pos.z;
        const float min_step = last ? 8.2f : 4.1f;
        if (planar_sq(pos, start) + dz*dz < min_step*min_step) return false;
    }
    return false;
}
}  // namespace

bool me_bot_point_reachable(World& w, Object* controller, Vec3 destination) {
    auto* pawn = w.get_object(controller, "Pawn");
    if (!pawn || !w.is_live(pawn) || !collision_world()) return false;
    // TdBotPawn (012355E0) rejects unsupported destinations before testing
    // the eye ray and starting the more expensive walking simulation.
    const auto at = w.get_vec(pawn, "Location");
    const float d2 = planar_sq(at, destination);
    if (d2 > w.get_float(pawn, "CMaxPathDistSq")) return false;
    const float scale = d2 > 1.e-8f ? 20.f / std::sqrt(d2) : 0.f;
    const Vec3 beyond{destination.x + scale*(destination.x-at.x),
                      destination.y + scale*(destination.y-at.y), destination.z};
    SweepHit hit;
    if (!me_trace::world_ray(pawn, beyond, {beyond.x, beyond.y, beyond.z - 150.f}, 0x2286, hit))
        return false;
    const Vec3 eye{at.x, at.y, at.z + w.get_float(pawn, "BaseEyeHeight")};
    if (me_trace::world_ray(pawn, eye, destination, 0x102286, hit)) return false;
    actor_test_spot(w, pawn, destination);
    return can_walk_to(w, controller, pawn, destination);
}
}  // namespace amr
