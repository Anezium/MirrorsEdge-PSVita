#include "me_navigation.h"

#include "actor_collision.h"
#include "linker.h"
#include "movement.h"
#include "particle_source.h"
#include "world.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <cstdint>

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
    }
}

void me_unlink_navigation(World& w, const std::unordered_set<Object*>& removed) {
    if (!w.world_info() || removed.empty()) return;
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
bool clear_to_node(Object* pawn, Vec3 from, Vec3 to, float from_height, float to_height) {
    auto* geometry = collision_world();
    if (!geometry) return false;
    ActorLineTrace policy{pawn, ActorTraceTargets::World};
    policy.flags = 0x2286;
    auto query = policy.geometry_query();
    const auto filter = blocking_volume_trace_filter(pawn, policy.flags);
    query.filter = &filter;
    SweepHit hit;
    auto clear = [&] {
        return !geometry->line_trace(from, to, {}, &hit, nullptr, -2.f, false, SweepContact::Any, &query);
    };
    if (clear()) return true;
    from.z += from_height;
    to.z += to_height;
    return clear();
}

// 011E7F00 requests a start anchor at the pawn's own position. Use the
// linked nodes for the local-overlap and nearby point portions of 00FB2340.
// A sight line alone is insufficient to jump the actor across a gap, so
// acquisition changes only the anchor and never the pawn transform.
Object* bot_start_point(World& w, Object* pawn) {
    const auto shape = actor_shape(w, pawn);
    const Vec3 loc = w.get_vec(pawn, "Location");
    const auto v = w.get_vec(pawn, "Velocity");
    const bool slow = v.x*v.x + v.y*v.y <= 310.f * 310.f;
    struct Candidate { Object* point; int distance_sq; };
    std::array<Candidate, 32> nearest;
    size_t count = 0;
    for (auto* node = w.get_object(w.world_info(), "NavigationPointList"); node;
         node = w.get_object(node, "nextNavigationPoint")) {
        const Vec3 n = w.get_vec(node, "Location");
        const float dx = n.x-loc.x, dy = n.y-loc.y, dz = n.z-loc.z;
        const float d2 = dx*dx + dy*dy + dz*dz;
        if (!(d2 <= 1200.f * 1200.f) || !w.is_live(node) || w.get_bool(node, "bBlocked") ||
            w.get_bool(node, "bDestinationOnly")) continue;
        // Stationary spawns on a PathNode share its XY but differ in
        // centre height by the difference in the two capsule heights.
        if (slow && dx*dx + dy*dy <= shape.half_extent.x * shape.half_extent.x &&
            std::fabs(dz) <= shape.half_extent.z) return node;
        const auto dist = int(d2);
        size_t i = count;
        while (i && dist < nearest[i - 1].distance_sq) {
            if (i < nearest.size()) nearest[i] = nearest[i - 1];
            --i;
        }
        if (i < nearest.size()) {
            nearest[i] = {node, dist};
            if (count < nearest.size()) ++count;
        }
    }
    // 00FB0540 tries the centre ray, then a ray between the two tops.
    for (size_t i = 0; i < count; ++i) {
        auto* node = nearest[i].point;
        if (clear_to_node(pawn, loc, w.get_vec(node, "Location"), shape.half_extent.z,
                          actor_shape(w, node).half_extent.z)) return node;
    }
    return nullptr;
}
}  // namespace

void me_find_bot_anchor(World& w, Object* controller) {
    auto* pawn = w.get_object(controller, "Pawn");
    if (!w.is_live(pawn)) return;
    me_set_bot_anchor(w, pawn, bot_start_point(w, pawn));
}
}  // namespace amr
