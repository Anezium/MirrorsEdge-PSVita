#include "frame_timers.h"
#include "me_navigation.h"
#include "me_path_fields.h"

#include "actor_collision.h"
#include "departures.h"
#include "linker.h"
#include "movement.h"
#include "me_trace.h"
#include "natives_engine.h"
#include "particle_life.h"
#include "particle_source.h"
#include "me_world.h"
#include "world.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <cstdint>
#include <unordered_map>

namespace amr {
namespace {
void enter_octree(World& w, NavOctree& tree);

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

// Where a path keeps its other end and the identifier of it.
struct CrossingEnd {
    explicit CrossingEnd(Object* o) : type(o ? o->cls : nullptr) {
        ++me_crossings.searches;
        const auto* end = apt::find_property(type, "End");
        const auto* record = end ? prop_struct_type(end) : nullptr;
        const auto* link = apt::find_property(record, "Nav");
        const auto* key = apt::find_property(record, "Guid");
        if (!link || !key) return;
        nav = end->offset + link->offset;
        id = end->offset + key->offset;
    }
    Class* type;
    int32_t nav = -1, id = -1;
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
    path::Rows<CrossingEnd> ends(false);
    each_node(w, [&](Object* node, const CrossingFields& row) {
        if (!row.links || !node->props || !row.crosses.flag(w, node)) return;
        const apt::Value list{row.links, node->props + row.links->offset};
        for (int i = 0, n = list.array().num; i < n; ++i) {
            auto* spec = list.element(i).object();
            if (!spec || !spec->props) continue;
            if (unload_slow) ends = path::Rows<CrossingEnd>(false);
            const auto& end = ends(spec);
            ++me_crossings.paths;
            if (end.nav < 0) continue;
            Guid id;
            std::memcpy(id.data(), spec->props + end.id, sizeof id);
            if (id != Guid{}) visit(spec, spec->props + end.nav, id);
        }
    });
}

void link_crossings(World& w) {
    std::unordered_map<Guid, std::vector<std::pair<Object*, uint8_t*>>, GuidHash> open;
    each_crossing(w, [&](Object* spec, uint8_t* nav, const Guid& id) {
        Object* target;
        std::memcpy(&target, nav, sizeof target);
        if (!target) open[id].push_back({spec, nav});
    });
    if (open.empty()) return;
    each_node(w, [&](Object* node, const CrossingFields& row) {
        if (!row.id || !node->props) return;
        Guid id;
        std::memcpy(id.data(), node->props + row.id->offset, sizeof id);
        const auto found = open.find(id);
        if (found == open.end()) return;
        for (auto& [spec, nav] : found->second) {
            std::memcpy(nav, &node, sizeof node);
            note_reference(spec, node);
        }
        open.erase(found);
    });
}

// 00FA4E70. A controller drops its anchor and its whole route when one of
// their nodes leaves, and its script goes on as if the move had ended.
void forget_nodes(World& w, Object* bot, const ObjectSet& removed) {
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

CrossingCount me_crossings;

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
        if (auto* state = w.vm().me_state) enter_octree(w, state->navigation);
    }
}

void me_unlink_navigation(World& w, const ObjectSet& removed) {
    if (!w.world_info() || removed.empty()) return;
    if (auto* state = w.vm().me_state) state->navigation.remove(removed);
    for (auto* a : w.controllers())
        if (!removed.count(a) && w.is_live(a)) forget_nodes(w, a, removed);
    each_crossing(w, [&](Object*, uint8_t* nav, const Guid&) {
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

// The line of a path and the slab around it.
struct PathLine {
    Vec3 dir;
    float length, height;
    NavOctree::Box box;

    struct End { Vec3 at, half; };

    static bool make(World& w, Object* from, Object* to, Object* spec, const path::SpecFields& edge, PathLine& out) {
        return make(w, {w.get_vec(from, "Location"), actor_shape(w, from).half_extent},
                    {w.get_vec(to, "Location"), actor_shape(w, to).half_extent}, spec, edge, out);
    }
    // 00FA1520. A path enters only if its two ends do not touch.
    static bool make(World& w, const End& from, const End& to, Object* spec, const path::SpecFields& edge,
                     PathLine& out) {
        const Vec3 p = from.at, q = to.at, a = from.half, b = to.half, way = minus(q, p);
        out.length = std::sqrt(dot(way, way));
        if (!(out.length > a.x + b.x)) return false;
        const float radius = float(edge.radius.number(w, spec));
        out.dir = {way.x / out.length, way.y / out.length, way.z / out.length};
        out.height = 2.f * edge.height.number(w, spec);
        const float x = std::fabs(out.dir.y * radius), y = std::fabs(out.dir.x * radius);
        out.box = {{std::min(p.x, q.x) - x, std::min(p.y, q.y) - y, std::min(p.z - a.z, q.z - b.z)},
                   {std::max(p.x, q.x) + x, std::max(p.y, q.y) + y, std::max(p.z - a.z, q.z - b.z) + out.height}};
        return true;
    }
};

// 00EB04D0. Each point of a level in the order of its list, then its paths.
// A path and its way back share one place: the first of them holds it.
void enter_octree(World& w, NavOctree& tree) {
    std::vector<Object*> fresh;
    for (auto* n = w.get_object(w.world_info(), "NavigationPointList"); n && !tree.holds(n);
         n = w.get_object(n, "nextNavigationPoint")) fresh.push_back(n);
    path::Rows<AnchorFields> rows{false};
    path::Rows<path::SpecFields> specs{false};
    // A point is the end of many paths. Nothing moves here: measure it once.
    std::unordered_map<Object*, PathLine::End> ends;
    const auto end_of = [&](Object* node) -> const PathLine::End& {
        const auto [row, first] = ends.try_emplace(node);
        if (first || begin_slow) {
            row->second = {w.get_vec(node, "Location"), actor_shape(w, node).half_extent};
            tree.measured();
        }
        return row->second;
    };
    const auto way_back = [&](Object* from, Object* to) -> Object* {
        if (begin_slow) return path::reach_spec(from, to);
        const auto list = rows(from).paths(from);
        for (int i = 0, count = list.array().num; i < count; ++i)
            if (auto* spec = list.element(i).object(); spec && specs(spec).target(spec) == to) return spec;
        return nullptr;
    };
    // The list begins with the level that came last.
    for (size_t end = fresh.size(); end;) {
        size_t begin = end - 1;
        while (begin && fresh[begin - 1]->outer == fresh[end - 1]->outer) --begin;
        for (size_t i = begin; i < end; ++i) {
            auto* node = fresh[i];
            if (tree.holds(node)) continue;
            const PathLine::End here = end_of(node);
            tree.insert({{minus(here.at, here.half), along(here.at, here.half, 1.f)}, node, nullptr});
            tree.note(node);
            const auto list = rows(node).paths(node);
            for (int k = 0, count = list.array().num; k < count; ++k) {
                auto* spec = list.element(k).object();
                if (!spec || !specs(spec).octree.flag(w, spec)) continue;
                auto* to = specs(spec).target(spec);
                if (!to || to == node || to->outer != node->outer) continue;
                if (tree.holds(to))
                    if (auto* back = way_back(to, node); back && specs(back).octree.flag(w, back)) continue;
                PathLine line;
                if (PathLine::make(w, here, end_of(to), spec, specs(spec), line)) tree.insert({line.box, node, spec});
            }
        }
        end = begin;
    }
}

// 00EAEC30, and 01239F60 for a move node.
bool usable_anchor(World& w, Object* node, Object* pawn, const AnchorFields& row) {
    if (row.type ? row.never : never_anchor(node)) return false;
    if (row.type ? row.move : apt::is_a(node, "TdMoveNode")) return row.skippable.flag(w, node);
    return !row.blocked.flag(w, node) && (!row.flying.flag(w, node) || w.get_bool(pawn, "bCanFly"));
}

// What the octree holds around a pawn, in its order.
struct Around {
    World& w;
    Object* pawn;
    Vec3 at, half;
    path::Rows<AnchorFields> rows{me_path_slow};
    path::Rows<path::SpecFields> specs{me_path_slow};
    std::vector<NavOctree::Entry> found;

    Around(World& world, Object* who, Vec3 loc)
        : w(world), pawn(who), at(loc), half(actor_shape(world, who).half_extent) {
        auto* state = w.vm().me_state;
        NavOctree own;  // a world without a session
        auto& tree = state ? state->navigation : own;
        enter_octree(w, tree);
        tree.visit({minus(at, half), along(at, half, 1.f)}, [&](const NavOctree::Entry& e) {
            if (w.is_live(e.node)) found.push_back(e);
        });
    }

    bool usable(Object* node, const AnchorFields& row) const { return usable_anchor(w, node, pawn, row); }
    bool from_here(Object* node, const AnchorFields& row, bool start) const {
        return start ? !row.destination_only.flag(w, node)
                     : !row.source_only.flag(w, node) && !row.make_source.flag(w, node);
    }

    // 00FA0820, the exact test of a path: the pawn against the slab along
    // the line, whose floor goes from the feet of one end to the other's.
    template<class Visit>
    void links(Visit visit) {
        for (const auto& e : found) {
            if (!e.path) continue;
            const auto& edge = specs(e.path);
            auto* to = edge.target(e.path);
            if (!to) continue;
            const auto& row = rows(e.node);
            const Vec3 from = row.position.location(w, e.node), end = rows(to).position.location(w, to);
            PathLine line;
            if (!PathLine::make(w, e.node, to, e.path, edge, line)) continue;
            const float a = actor_shape(w, e.node).half_extent.z, b = actor_shape(w, to).half_extent.z;
            const float t = dot(minus(at, from), line.dir);
            const Vec3 foot = along(from, line.dir, t);
            const float cooked = float(edge.distance.number(w, e.path));
            const float part = cooked != 0.f ? t * t / (cooked * cooked) : 0.f;
            const float floor_z = foot.z - (a + part * (b - a));
            const float x = at.x - foot.x, y = at.y - foot.y, room = edge.radius.number(w, e.path) + half.x;
            if (floor_z > at.z + half.z || at.z - half.z > floor_z + line.height || x*x + y*y > room * room) continue;
            const Vec3 d = minus(from, at);
            if (visit(Near{e.node, &row, from, dot(d, d)}, e.path, edge, to, end, foot)) return;
        }
    }
};

bool clear_ray(Object* pawn, Vec3 from, Vec3 to, const RouteRays* rays) {
    return collision_world() && !me_trace::world_blocks(pawn, from, to, 0x2286, RayPurpose::Route,
                                                        rays ? rays->batch : 0);
}

bool clear_to_node(Object* pawn, Vec3 from, Vec3 to, float from_height, float to_height, const RouteRays* rays) {
    if (clear_ray(pawn, from, to, rays)) return true;
    from.z += from_height;
    to.z += to_height;
    return clear_ray(pawn, from, to, rays);
}

}  // namespace

RouteRays::RouteRays(Vec3 at) : from(at) {
    if (!search_slow && !me_path_slow && collision_world()) batch = collision_world()->next_probe_batch();
}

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
bool me_bot_clear_way(World& w, Object* pawn, Vec3 to, RouteRays* rays) {
    const Vec3 at = w.get_vec(pawn, "Location"), way = minus(to, at);
    const bool keep = rays && rays->batch && std::memcmp(&at, &rays->from, sizeof at) == 0;
    if (keep)
        for (size_t i = 0; i < rays->count; ++i)
            if (std::memcmp(&rays->ways[i].to, &to, sizeof to) == 0) return rays->ways[i].clear;
    const float length = std::sqrt(dot(way, way)), radius = actor_shape(w, pawn).half_extent.x;
    const float s = length > 1.e-4f ? radius / length : 0.f;
    const Vec3 side{way.y * s, -way.x * s, way.z * s};
    const bool clear = clear_ray(pawn, minus(at, side), minus(to, side), rays) &&
                       clear_ray(pawn, along(at, side, 1.f), along(to, side, 1.f), rays);
    if (keep && rays->count < rays->ways.size()) rays->ways[rays->count++] = {to, clear};
    return clear;
}

// Part of 011ECF30: the nearest node of a route at the end of a link he
// stands on.
Object* me_node_on_link(World& w, Object* pawn, const std::vector<Object*>& route) {
    Object* found = nullptr;
    Around tree(w, pawn, w.get_vec(pawn, "Location"));
    tree.links([&](const Near&, Object*, const path::SpecFields&, Object* to, Vec3, Vec3) {
        for (auto* node : route)
            if (node == to && !w.get_bool(node, "bNeedsVelocityToTrigger")) found = node;
        return found != nullptr;
    });
    return found;
}

// 00FB2340. The node of a place: the first node he stands on, when he is slow,
// else the nearer end of a link he stands on, else the nearest node in sight. A
// sight line alone is insufficient to jump the actor across a gap, so
// acquisition changes only the anchor and never the pawn transform.
Object* me_nearby_node(World& w, Object* pawn, Vec3 loc, bool start, float* away, RouteRays* rays) {
    Around tree(w, pawn, loc);
    const auto v = w.get_vec(pawn, "Velocity");
    if (away) *away = 0.f;
    if (v.x*v.x + v.y*v.y <= 310.f * 310.f)
        for (const auto& e : tree.found)
            if (const auto& row = tree.rows(e.node);
                !e.path && tree.usable(e.node, row) && tree.from_here(e.node, row, start)) return e.node;
    Object* best = nullptr;
    float closest = INFINITY;
    const int flags = path::capabilities(w, pawn), fall = path::fall_speed(w, pawn);
    tree.links([&](const Near& from, Object* spec, const path::SpecFields& edge, Object* to, Vec3 end, Vec3 foot) {
        const auto& row = tree.rows(to);
        if (row.special.flag(w, to) || row.destination_only.flag(w, to) ||
            edge.radius.number(w, spec) < int(tree.half.x) || edge.height.number(w, spec) < int(tree.half.z) ||
            (edge.flags.number(w, spec) & ~flags) || edge.landing.number(w, spec) > fall) return false;
        auto offer = [&](Object* node, const AnchorFields& fields, float d2) {
            if (!(closest > d2) || (start && !fields.paths(node).array().num) || !clear_ray(pawn, loc, foot, rays)) return;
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
    struct Candidate { Near point; int distance_sq; };
    std::array<Candidate, 32> nearest;
    size_t count = 0;
    for (auto* node = w.get_object(w.world_info(), "NavigationPointList"); node;) {
        const auto& row = tree.rows(node);
        const Vec3 to = row.position.location(w, node), d = minus(to, loc);
        const float d2 = dot(d, d);
        if (d2 <= 1200.f * 1200.f && w.is_live(node) && tree.usable(node, row) && tree.from_here(node, row, start)) {
            const auto dist = int(d2);
            size_t i = count;
            while (i && dist < nearest[i - 1].distance_sq) {
                if (i < nearest.size()) nearest[i] = nearest[i - 1];
                --i;
            }
            if (i < nearest.size()) {
                nearest[i] = {{node, &row, to, d2}, dist};
                if (count < nearest.size()) ++count;
            }
        }
        node = row.next.link(w, node);
    }
    // 00FB0540 tries the centre ray, then a ray between the two tops.
    for (size_t i = 0; i < count; ++i) {
        const auto& n = nearest[i].point;
        if (!clear_to_node(pawn, loc, n.at, tree.half.z, actor_shape(w, n.node).half_extent.z, rays)) continue;
        if (away) *away = std::sqrt(n.distance_sq);
        return n.node;
    }
    return nullptr;
}

void me_find_bot_anchor(World& w, Object* controller) {
    auto* pawn = w.get_object(controller, "Pawn");
    if (!w.is_live(pawn)) return;
    // 011E8040: the leader of a wide wall of shields looks with the size of the wall.
    Object* shape = nullptr;
    if (apt::is_a(controller, "TdAI_Riot") && w.get_bool(controller, "IAmShieldMaster") && me_wall_is_wide(controller))
        shape = w.get_object(w.get_object(controller, "myPawn"), "CylinderComponent");
    const float radius = w.get_float(shape, "CollisionRadius");
    if (shape) w.set_float(shape, "CollisionRadius", w.get_float(controller, "FormationCollisionRadius"));
    auto* node = me_nearby_node(w, pawn, w.get_vec(pawn, "Location"), true);
    if (shape) w.set_float(shape, "CollisionRadius", radius);
    me_set_bot_anchor(w, pawn, node);
}

// TdAI_Riot::IsWide (011EAF30): somebody holds the fourth or the fifth place.
bool me_wall_is_wide(Object* controller) {
    const auto clients = apt::property(controller, "Clients");
    if (!clients) return false;
    const int count = clients.array().num;
    return (count > 3 && clients.element(3).object()) || (count > 4 && clients.element(4).object());
}

// TdAIController::UpdateAnchor (011E7EC0).
void me_update_bot_anchor(World& w, Object* controller) {
    if (w.get_bool(controller, "scriptingActivated")) return;
    w.event(controller, "SetBestAnchor");
    auto* pawn = w.get_object(controller, "Pawn");
    if (!pawn || w.get_object(pawn, "Anchor")) return;
    if (w.get_byte(w.get_object(controller, "myPawn"), "MovementState") == 1) w.event(controller, "NoReachableAnchor");
}

// TdAIController::GetNearestAnchor (011EAC10): the nearest usable node of the
// level in a straight line, in the network where the pawn stood last.
Object* me_nearest_anchor(World& w, Object* controller) {
    auto* pawn = w.get_object(controller, "Pawn");
    if (!pawn) return nullptr;
    const auto number = [](Object* o, const char* name) { return apt::property(o, name).as<int32_t>(PropKind::Int); };
    const int32_t mask = number(controller, "PathNetworkMask");
    const int32_t network = number(w.get_object(controller, "myPawn"), "LastAnchorNetworkId");
    const Vec3 at = w.get_vec(pawn, "Location");
    path::Rows<AnchorFields> rows{me_path_slow};
    Object* best = nullptr;
    float nearest = 0.f;
    for (auto* node = w.get_object(w.world_info(), "NavigationPointList"); node;) {
        const auto& row = rows(node);
        if (usable_anchor(w, node, pawn, row) && (!network || (number(node, "NetworkID") & mask) == (mask & network))) {
            const Vec3 d = minus(row.position.location(w, node), at);
            const float distance = (d.x*d.x + d.z*d.z) + d.y*d.y;
            if (!best || nearest > distance) {
                best = node;
                nearest = distance;
            }
        }
        node = row.next.link(w, node);
    }
    return best;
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
                                                    SweepContact::Any, batch, me_path_slow ? nullptr : &blockers,
                                                    batch && !probe_batch_slow);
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
    if (!me_trace::world_blocks(pawn, beyond, {beyond.x, beyond.y, beyond.z - 150.f}, 0x2286, RayPurpose::Ground))
        return false;
    const Vec3 eye{at.x, at.y, at.z + w.get_float(pawn, "BaseEyeHeight")};
    if (me_trace::world_blocks(pawn, eye, destination, 0x102286, RayPurpose::Reach)) return false;
    actor_test_spot(w, pawn, destination);
    return can_walk_to(w, controller, pawn, destination);
}
}  // namespace amr
