// Navigation for the v536 patrol controllers. A reach spec is directed.
// Keep the script's RouteCache in travel order, separate from the open list.
#include "frame_timers.h"
#include "me_helicopter.h"
#include "me_ai.h"
#include "me_navigation.h"
#include "me_path_fields.h"
#include "me_bot_motion.h"
#include "me_parkour.h"

#include "actor_collision.h"
#include "particle_source.h"
#include "ue_math.h"
#include "world.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <cstdio>
#include <optional>
#include <queue>
#include <stdexcept>

namespace amr {
bool travel_slow = std::getenv("ME_TRAVEL_SLOW") != nullptr;
bool search_slow = std::getenv("ME_SEARCH_SLOW") != nullptr;
namespace {

using path::reach_spec;
using path::endpoint;

constexpr int kBlocked = 10000000;
int integer(World& w, Object* o, const char* field) {
    auto* p = w.prop_of(o, field);
    int32_t n = 0;
    if (p && p->pk == PropKind::Int && o->props) std::memcpy(&n, o->props + p->offset, sizeof n);
    return n;
}
void set_int(World& w, Object* o, const char* field, int32_t value) {
    auto* p = w.prop_of(o, field);
    if (p && p->pk == PropKind::Int && o->props) std::memcpy(o->props + p->offset, &value, sizeof value);
}

ScriptArray& object_array(World& w, Object* o, const char* field) {
    auto* p = w.prop_of(o, field);
    if (!p || p->pk != PropKind::Array || !prop_inner(p) ||
        prop_element_stride(prop_inner(p)) != sizeof(Object*))
        throw VmError{std::string("invalid navigation array ") + field};
    return *reinterpret_cast<ScriptArray*>(o->props + p->offset);
}

float distance(Vec3 a, Vec3 b) {
    const float x = b.x - a.x, y = b.y - a.y, z = b.z - a.z;
    return std::sqrt(x*x + y*y + z*z);
}
// With the wide sum of the PC.
float exact_length(Vec3 v) { return float(std::sqrt((double(v.y)*v.y + double(v.z)*v.z) + double(v.x)*v.x)); }
float distance_xy(Vec3 a, Vec3 b) {
    const float x = b.x - a.x, y = b.y - a.y;
    return std::sqrt(x*x + y*y);
}
Vec3 direction(Vec3 a, Vec3 b) {
    float len = distance_xy(a, b);
    return len > .0001f ? Vec3{(b.x-a.x)/len, (b.y-a.y)/len, 0.f} : Vec3{};
}

// UNavigationPoint::Occupy and Unoccupy (00EB9880 / 00EB53D0).
// The engine keeps a distinct counter even when a user has already left.
void path_usage(World& w, Object* point, Object* user, bool join) {
    auto& users = object_array(w, point, "Users");
    auto** list = static_cast<Object**>(users.data);
    int usage = integer(w, point, "UsageCount");
    if (join) {
        for (int i = 0; i < users.num; ++i)
            if (list[i] == user) return;
        const int idx = users.num;
        array_resize(users, idx + 1, sizeof(Object*));
        static_cast<Object**>(users.data)[idx] = user;
        note_reference(point, user);
        set_int(w, point, "UsageCount", usage + 1);
    } else if (usage > 0) {
        set_int(w, point, "UsageCount", usage - 1);
        int n = 0;
        for (int i = 0; i < users.num; ++i)
            if (list[i] != user) list[n++] = list[i];
        if (n != users.num) array_resize(users, n, sizeof(Object*));
    }
}

template<bool join>
void td_occupy(Vm& vm, Frame& f, Object* point, uint8_t*) {
    auto* user = vm.get_object(f);
    vm.finish(f);
    path_usage(*vm.world, point, user, join);
}

void td_usage(Vm& vm, Frame& f, Object* point, uint8_t* result) {
    vm.finish(f);
    if (result) put_int(result, integer(*vm.world, point, "UsageCount"));
}

void td_reach_spec(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    auto* to = vm.get_object(f);
    vm.finish(f);
    if (result) put_object(result, reach_spec(self, to));
}

using path::Field;
using path::SpecFields;

struct NodeFields : path::Nearby {
    explicit NodeFields(Object* o)
        : Nearby(o), cover(o && apt::is_a(o, "CoverSlotMarker")), move(o && apt::is_a(o, "TdMoveNode")) {}

    bool cover, move;
    Field previous{type, "previousPath"};
    Field next_ordered{type, "nextOrdered"};
    Field prev_ordered{type, "prevOrdered"};
    Field visited{type, "bAlreadyVisited"};
    Field endpoint{type, "bEndPoint"};
    Field transient_end{type, "bTransientEndPoint"};
    Field weight{type, "visitedWeight"};
    Field extra{type, "ExtraCost"};
    Field transient{type, "TransientCost"};
    Field fear{type, "FearCost"};
    Field cost{type, "Cost"};
    Field special{type, "SpecialMoveCost"};
    const Property* links = apt::find_property(type, "PathList");
    bool direct = !search_slow && next.holds(PropKind::Object) && previous.holds(PropKind::Object) &&
                  next_ordered.holds(PropKind::Object) && prev_ordered.holds(PropKind::Object) &&
                  position.holds(PropKind::Struct) && blocked.holds(PropKind::Bool) &&
                  visited.holds(PropKind::Bool) && endpoint.holds(PropKind::Bool) &&
                  transient_end.holds(PropKind::Bool) && weight.holds(PropKind::Int) &&
                  extra.holds(PropKind::Int) && transient.holds(PropKind::Int) && fear.holds(PropKind::Int) &&
                  cost.holds(PropKind::Int) && (!move || special.holds(PropKind::Int));

    apt::Value paths(Object* node) const {
        if (!type) return apt::property(node, "PathList");
        return {links, links && node->props ? node->props + links->offset : nullptr};
    }
};

// What all links out of one node have in common: the place he comes from and
// the bots that already use the node. Nothing changes it while the search
// looks at those links.
struct Leaving {
    Object *prev, *from;
    const NodeFields &prior_node, &source;
    bool keep;  // the reference search asks again for each link
    bool placed = false;
    int others = -1;
    Vec3 at{}, prior{};

    void place(World& w) {
        if (placed && keep) return;
        placed = true;
        at = source.position.location(w, from);
        if (prev) prior = direction(prior_node.position.location(w, prev), at);
    }
};

// 0x011e7c00: too short a run after too sharp a turn. `dot` compares the two directions.
bool short_run(float dot, float length) {
    return (length < 500.f && dot < -.5f) || (length < 450.f && dot < -.3f) || (length < 400.f && dot < -.1f) ||
           (length < 350.f && dot < .2f) || (length < 300.f && dot < .5f);
}

// What a link with a move costs more than a walk, TdMoveReachSpec 0x012433b0 and TdReachSpec_Vault 0x01244410.
int move_cost(World& w, Object* spec, Object* prev, Object* from, Object* to) {
    int total = 0;
    auto* before = prev && !apt::is_a(spec, "TdReachSpec_GrabHeave") ? w.get_object(prev, "previousPath") : nullptr;
    if (before) {
        const auto a = w.get_vec(before, "Location"), b = w.get_vec(prev, "Location"), c = w.get_vec(from, "Location");
        const auto dir = direction({a.x, a.y, 0}, {b.x, b.y, 0});
        const float x = c.x - b.x, y = c.y - b.y, length = detmath::sqrt(x*x + y*y), scale = 1.f / length;
        if (short_run(y*scale*dir.y + scale*x*dir.x, length)) total += integer(w, spec, "WalkToNodeCost");
    }
    if (apt::is_a(spec, "TdReachSpec_Vault") && apt::is_a(to, "TdMoveNode_Vault"))
        total += integer(w, to, w.get_bool(spec, "bHighVault") ? "iHighVaultCost" : "iVaultOntoCost");
    return total;
}

// TdReachSpec::CostFor (0123CFF0). The radius, flags and current limits
// apply to the querying pawn. Extra and transient costs belong to the node.
struct Travel {
    World& w;
    Object *bot, *pawn, *anchor, *goal, *limits;
    Vec3 origin, size;
    int fall_speed;
    int capabilities;
    bool safer;
    apt::Value old_path;
    std::optional<path::TravelInputs> inputs;

    Travel(World& world, Object* who, Object* p, Object* start, Object* target, Vec3 finish)
        : w(world), bot(who), pawn(p), anchor(start), goal(target), limits(w.get_object(bot, "PathLimits")),
          origin(w.get_vec(pawn, "Location")), size(actor_shape(w, pawn).half_extent),
          fall_speed(path::fall_speed(w, pawn)),
          capabilities(path::capabilities(w, pawn)),
          safer(w.get_bool(bot, "bUseSaferPaths")), old_path(apt::property(bot, "OldPath")) {
        if (limits && (!w.get_bool(limits, "bEnabled") || me_inside_path_limits(w, limits, finish)))
            limits = nullptr;
    }

    // Keep the edge loop and its most frequent tests together. The
    // populated-path penalty still reads the live list of users.
    template<bool direct = false>
#if defined(__GNUC__)
    __attribute__((always_inline))
#endif
    inline int cost(Object* spec, const SpecFields& edge, Leaving& leaving,
                    Object* to, const NodeFields& target) const {
        if (!spec || !to || !w.is_live(to) ||
            (edge.type ? edge.proscribed : apt::is_a(spec, "ProscribedReachSpec")) ||
            edge.radius.number<direct>(w, spec) < int(size.x) || edge.height.number<direct>(w, spec) < int(size.z) ||
            edge.landing.number<direct>(w, spec) > fall_speed ||
            target.blocked.flag<direct>(w, to) ||
            (to != goal && (target.type ? target.cover : apt::is_a(to, "CoverSlotMarker"))))
            return kBlocked;
        const int flags = edge.flags.number<direct>(w, spec);
        if (flags & ~capabilities) return kBlocked;
        const auto end = target.position.location<direct>(w, to);
        if (limits && !me_inside_path_limits(w, limits, end)) return kBlocked;
        if (inputs) {
            if (inputs->contains(spec)) return 1;
        } else if (!safer) {
            for (int i = 0, n = old_path.array().num; i < n; ++i)
                if (old_path.element(i).object() == spec) return 1;
        }
        int64_t total = int64_t(edge.distance.number<direct>(w, spec)) + target.cost.number<direct>(w, to);
        if (target.type ? target.move : apt::is_a(to, "TdMoveNode")) total += target.special.number<direct>(w, to);
        leaving.place(w);
        auto* from = leaving.from;
        const auto dir = direction(leaving.at, end);
        if (leaving.prev) {
            const auto prior = leaving.prior;
            const float dot = std::clamp(dir.x*prior.x + dir.y*prior.y, 0.f, 1.f);
            total += int(edge.turn.number<direct>(w, spec) * (1.f - dot*dot));
        }
        if (end.z - origin.z > 200.f) total += edge.height_diff.number<direct>(w, spec);
        if (flags & 8) total += edge.jump.number<direct>(w, spec);
        if (edge.type ? edge.move : apt::is_a(spec, "TdMoveReachSpec")) total += move_cost(w, spec, leaving.prev, from, to);
        if (!safer && from == anchor && (inputs ? inputs->distance : w.get_float(bot, "EnemyDistance")) > 800.f) {
            const auto v = w.get_vec(pawn, "Velocity");
            const float walk = w.get_float(pawn, "AnimationWalkSpeed") + 5.f;
            if (v.x*v.x + v.y*v.y > walk*walk) {
                float front[3];
                rot_to_vector(0, w.get_rot(pawn, "Rotation").yaw, front);
                if (dir.x*front[0] + dir.y*front[1] < .8f)
                    total += edge.direction_switch.number(w, spec);
            }
        }
        if (inputs ? inputs->avoid : !safer && w.get_bool(bot, "bAvoidPopulatedPaths") && w.get_object(bot, "Enemy")) {
            int others = leaving.others;
            if (others < 0 || !leaving.keep) {
                const auto peers = apt::property(from, "Users");
                const float threshold = inputs ? inputs->threshold : w.get_float(bot, "EnemyDistance") +
                    (w.get_float(bot, "EnemyDistance2d") < 800.f ? 50.f : 400.f);
                others = 0;
                for (int i = 0, n = peers.array().num; i < n; ++i) {
                    auto* peer = peers.element(i).object();
                    if (peer && peer != bot && w.get_float(peer, "EnemyDistance2d") <= threshold)
                        ++others;
                }
                leaving.others = others;
            }
            if (others) {
                float penalty = inputs ? inputs->populated : w.get_float(bot, "PopulatedPathsCost");
                if (!(penalty > 0.f)) penalty = w.get_float(spec, "UsageCost");
                total += int64_t(float(total) * penalty * (1.f + .05f * (others - 1)));
            }
        }
        return int(std::clamp<int64_t>(total, 1, kBlocked));
    }
};

// APawn::ReachedPoint (00F31800) passes a null goal into +334.
// 012368F0 only adds DestinationOffset when a goal actor is present.
bool reached(World& w, Object* pawn, Vec3 point, Object* goal) {
    const auto at = w.get_vec(pawn, "Location");
    const auto size = actor_shape(w, pawn).half_extent;
    const auto target = goal && apt::is_a(goal, "Pawn") ? actor_shape(w, goal).half_extent : Vec3{};
    const float tolerance = size.x + target.x + (goal ? w.get_float(pawn, "DestinationOffset") : 0.f);
    const auto xy = distance_xy(at, point);
    if (xy > tolerance) {
        if (xy >= 100.f) return false;
        auto* bot = w.get_object(pawn, "Controller");
        const auto bots = apt::property(w.get_object(bot, "AIManager"), "AIControllers");
        bool occupied = false;
        for (int i = 0, n = bots.array().num; i < n; ++i) {
            auto* other = bots.element(i).object();
            if (!other || other == bot || !w.get_bool(other, "bIsImmobile")) continue;
            auto* peer = w.get_object(other, "Pawn");
            if (peer && distance_xy(w.get_vec(peer, "Location"), point) < 50.f) {
                occupied = true;
                break;
            }
        }
        if (!occupied) return false;
    }
    const auto* cls = pawn->cls;
    auto* def = cls ? cls->cdo : nullptr;
    auto* cylinder = w.get_object(def, "CollisionCylinder");
    const float height = std::max(size.z, w.get_float(cylinder, "CollisionHeight"));
    return point.z - at.z <= 2.f*height - size.z + target.z &&
           at.z - point.z <= size.z + target.z;
}

void td_reached_point(Vm& vm, Frame& f, Object* pawn, uint8_t* result) {
    Vec3 point{};
    vm.get_struct(f, &point, sizeof point);
    auto* next = vm.get_object(f);
    vm.finish(f);
    const bool ok = reached(*vm.world, pawn, point, nullptr);
    if (ok && apt::is_a(next, "NavigationPoint")) me_set_bot_anchor(*vm.world, pawn, next);
    if (result) put_bool(result, ok);
}

bool reachable(World& w, Object* bot, Object* pawn, Object* target) {
    if (!w.is_live(target) || (w.get_byte(target, "Physics") == 4 && !w.get_bool(pawn, "bCanFly")))
        return false;
    const auto dest = w.get_vec(target, "Location");
    const bool nav = apt::is_a(target, "NavigationPoint");
    if (reached(w, pawn, dest, target)) {
        if (nav) me_set_bot_anchor(w, pawn, target);
        return true;
    }
    auto* start = w.get_object(pawn, "Anchor");
    if (nav && start && w.is_live(start)) {
        auto* spec = reach_spec(start, target);
        if (!spec || w.get_bool(target, "bSpecialMove")) return false;
        const Travel travel(w, bot, pawn, start, target, dest);
        const NodeFields named(nullptr);
        Leaving leaving{nullptr, start, named, named, false};
        return travel.cost(spec, SpecFields(nullptr), leaving, target, named) < kBlocked;
    }
    return me_bot_point_reachable(w, bot, dest);
}

void td_actor_reachable(Vm& vm, Frame& f, Object* bot, uint8_t* result) {
    auto* target = vm.get_object(f);
    vm.finish(f);
    auto& w = *vm.world;
    auto* pawn = w.get_object(bot, "Pawn");
    bool ok = false;
    if (pawn && target && w.is_live(pawn)) {
        const auto from = w.get_vec(pawn, "Location");
        const auto last = w.get_vec(bot, "FailedReachLocation");
        const float t = w.get_float(w.world_info(), "TimeSeconds");
        if (target != w.get_object(bot, "LastFailedReach") || t != w.get_float(bot, "FailedReachTime") ||
            from.x != last.x || from.y != last.y || from.z != last.z) {
            ok = me_is_helicopter(w, pawn) ? me_helicopter_can_reach(w, pawn, target)
                                           : reachable(w, bot, pawn, target);
            if (!ok) {
                w.set_object(bot, "LastFailedReach", target);
                w.set_float(bot, "FailedReachTime", t);
                w.set_vec(bot, "FailedReachLocation", from);
            }
        }
    }
    if (result) put_bool(result, ok);
}

// The cosine of the angle at a between b and c.
float cosine(Vec3 a, Vec3 b, Vec3 c) {
    const Vec3 u{b.x - a.x, b.y - a.y, b.z - a.z}, v{c.x - a.x, c.y - a.y, c.z - a.z};
    const float lu = distance(a, b), lv = distance(a, c);
    return lu > 1.e-4f && lv > 1.e-4f ? (u.x*v.x + u.y*v.y + u.z*v.z) / (lu * lv) : 0.f;
}

// ATdBotPawn::ValidAnchor (01233200). A search starts at the node he stands
// on or the one a move holds for him, never at one he has left.
bool valid_anchor(World& w, Object* pawn) {
    auto* node = w.get_object(pawn, "Anchor");
    if (!node || !w.is_live(node)) return false;
    if (!w.get_bool(pawn, "bForceKeepAnchor")) {
        const Vec3 size = actor_shape(w, pawn).half_extent;
        const bool crouch = w.get_bool(pawn, "bCanCrouch");
        const auto room = apt::property(node, "MaxPathSize");
        if (w.get_bool(node, "bBlocked") ||
            room.field("Radius").as<float>(PropKind::Float) < (crouch ? w.get_float(pawn, "CrouchRadius") : size.x) ||
            room.field("Height").as<float>(PropKind::Float) < (crouch ? w.get_float(pawn, "CrouchHeight") : size.z) ||
            !reached(w, pawn, w.get_vec(node, "Location"), node)) return false;
    }
    w.set_float(pawn, "LastValidAnchorTime", w.get_float(w.world_info(), "TimeSeconds"));
    w.set_object(pawn, "LastAnchor", node);
    return true;
}

// 011ECF30. The route starts at the anchor unless he can go straight to the
// node after it: moving that way, or standing on a link that leads there.
Object* first_node(World& w, Object* bot, Object* pawn, Object* start, const std::vector<Object*>& route, float away,
                   RouteRays& rays) {
    if (route.empty()) return start;
    auto* next = route.front();
    const bool needs_speed = w.get_bool(next, "bNeedsVelocityToTrigger");
    const Vec3 at = w.get_vec(pawn, "Location"), to = w.get_vec(next, "Location");
    if (w.get_byte(pawn, "CurrentWalkingState")) {
        if (needs_speed) return start;
        if (next == w.get_object(bot, "OldMoveTarget")) return next;
        if (w.get_float(pawn, "VelocityMagnitude2D") > w.get_float(pawn, "AnimationWalkSpeed") + 5.f ||
            std::abs(integer(w, pawn, "CurrentRotationSpeed")) >= integer(w, pawn, "MaxRotationSpeed")) {
            const auto v = w.get_vec(pawn, "Velocity");
            const float ahead = cosine(at, {at.x + v.x, at.y + v.y, at.z + v.z}, to);
            if (ahead <= .7f && ahead >= -.5f) return start;
        }
        return me_bot_clear_way(w, pawn, to, &rays) ? next : start;
    }
    if (!(away > 0.f)) return next;
    if (auto* on = me_node_on_link(w, pawn, route)) return on;
    return !needs_speed && me_bot_clear_way(w, pawn, to, &rays) ? next : start;
}

void advance_route(World& w, Object* bot, Object* pawn);

// End of ATdAIController::SetRouteCache (011EF6A0) and 011ED220.
void trim_route(World& w, Object* bot, Object* pawn, RouteRays& rays) {
    auto& route = object_array(w, bot, "RouteCache");
    auto node = [&](int i) { return static_cast<Object**>(route.data)[i]; };
    const auto at = w.get_vec(pawn, "Location");
    // Past the node before a jump, with the speed for it: straight to the jump.
    if (route.num > 1 && w.get_bool(node(1), "bNeedsVelocityToTrigger") &&
        w.get_float(pawn, "VelocityMagnitude") > 400.f) {
        Vec3 jump = w.get_vec(node(1), "Location"), before = w.get_vec(node(0), "Location"), here = at;
        const Vec3 u = direction(jump, before);
        float front[3];
        const auto facing = w.get_rot(pawn, "Rotation");
        rot_to_vector(facing.pitch, facing.yaw, front);
        const Vec3 v = direction(jump, here);
        if (u.x*v.x + u.y*v.y > .95f && front[0]*u.x + front[1]*u.y < -.95f && me_bot_clear_way(w, pawn, jump, &rays))
            advance_route(w, bot, pawn);
    }
    // On his way to a node that the new route also passes: keep to it.
    auto *target = w.get_object(bot, "OldMoveTarget"), *anchor = w.get_object(bot, "OldAnchor");
    const auto old = apt::property(bot, "OldPath");
    auto* left = old.array().num ? old.element(0).object() : nullptr;
    if (!target || !anchor || !route.num || !left || !w.get_object(left, "Start") ||
        (target == node(0) && anchor == w.get_object(pawn, "Anchor")) ||
        (apt::is_a(target, "NavigationPoint") && w.get_bool(target, "bIsSpecialMove"))) return;
    int i = 0;
    while (i < route.num && node(i) != target) ++i;
    if (i == route.num || !me_bot_clear_way(w, pawn, w.get_vec(target, "Location"), &rays) ||
        !me_bot_clear_way(w, pawn, w.get_vec(anchor, "Location"), &rays)) return;
    auto** nodes = static_cast<Object**>(route.data);
    std::memmove(nodes, nodes + i, (route.num - i) * sizeof(Object*));
    array_resize(route, route.num - i, sizeof(Object*));
    me_set_bot_anchor(w, pawn, anchor);
}

// Equal accumulated weights retain the first link selected by the cooked
// PathList. Never use pointer values to break ties on host and ARM.
struct Pending {
    int weight, ordinal;
    Object* node;
    bool operator<(const Pending& rhs) const {
        return weight == rhs.weight ? ordinal > rhs.ordinal : weight > rhs.weight;
    }
};

Object* find_path(World& w, Object* bot, Object* actor, Vec3 finish, int max_length, bool partial) {
    perf::FrameTimer timer(&perf::FrameTimers::path);
    auto* pawn = w.get_object(bot, "Pawn");
    if (!pawn || !w.is_live(pawn)) return nullptr;
    w.set_bool(bot, "bPreparingMove", false);
    w.set_float(bot, "LastRouteFind", w.get_float(w.world_info(), "TimeSeconds"));
    auto& cache = object_array(w, bot, "RouteCache");
    array_resize(cache, 0, sizeof(Object*));
    w.set_object(bot, "RouteGoal", nullptr);
    w.set_float(bot, "RouteDist", 0.f);
    w.set_float(pawn, "NextPathRadius", 0.f);
    const auto at = w.get_vec(pawn, "Location");
    // No script and no motion until the route is ready.
    RouteRays rays(at);
    float start_away = 0.f, end_away = 0.f;
    auto* start = w.get_object(pawn, "Anchor");
    const bool kept = valid_anchor(w, pawn);
    if (!kept) {
        start = me_nearby_node(w, pawn, at, true, &start_away, &rays);
        me_set_bot_anchor(w, pawn, start);
    }
    if (!start) return nullptr;
    auto* end = apt::is_a(actor, "NavigationPoint") ? actor
              : apt::is_a(actor, "Pawn") && valid_anchor(w, actor) ? w.get_object(actor, "Anchor") : nullptr;
    const bool given = end && w.is_live(end);
    if (given) end_away = distance(w.get_vec(end, "Location"), finish);
    else end = me_nearby_node(w, pawn, finish, false, &end_away, &rays);
    if (!end) return nullptr;
    // Both ends at one node: he stays, or goes to the node first.
    if (end == start && !(kept && given)) {
        auto* only = start;
        if (!(w.get_float(pawn, "VelocityMagnitude") > 350.f)) {
            const auto origin = w.get_vec(start, "Location");
            if (reached(w, pawn, origin, actor) || cosine(origin, finish, at) > .9f)
                only = apt::is_a(actor, "NavigationPoint") ? actor : nullptr;
        }
        if (!only) return nullptr;
        array_resize(cache, 1, sizeof(Object*));
        *static_cast<Object**>(cache.data) = only;
        note_reference(bot, only);
        return only;
    }
    const int mask = integer(w, bot, "PathNetworkMask");
    const int a = integer(w, start, "NetworkID"), b = integer(w, end, "NetworkID");
    if ((a & mask) != (b & mask) && a != -1 && b != -1) return nullptr;
    if (max_length <= 0 || max_length > kBlocked) max_length = kBlocked;
    auto search = [&](bool slow, auto remember) -> Object* {
        Travel travel(w, bot, pawn, start, actor, finish);
        if (!slow && !travel_slow && !travel.safer) travel.inputs.emplace(w, bot, travel.old_path);
        path::Rows<NodeFields> nodes(slow);
        path::Rows<SpecFields> specs(slow);
        bool have_start = false, have_end = false;
        const auto reset = [&](auto kind, Object* p, const NodeFields& row) {
            constexpr bool direct = decltype(kind)::value;
            row.previous.set_link<direct>(w, p, nullptr);
            row.next_ordered.set_link<direct>(w, p, nullptr);
            row.prev_ordered.set_link<direct>(w, p, nullptr);
            row.visited.set_flag<direct>(w, p, false);
            row.endpoint.set_flag<direct>(w, p, p == end || row.transient_end.flag<direct>(w, p));
            row.transient_end.set_flag<direct>(w, p, false);
            row.weight.store<direct>(w, p, kBlocked);
            const auto cost = int64_t(row.extra.number<direct>(w, p)) + row.transient.number<direct>(w, p) +
                              row.fear.number<direct>(w, p);
            row.cost.store<direct>(w, p, int(std::clamp<int64_t>(cost, -kBlocked, kBlocked)));
            row.transient.store<direct>(w, p, 0);
            return row.next.link<direct>(w, p);
        };
        for (auto* p = w.get_object(w.world_info(), "NavigationPointList"); p;) {
            const auto& row = nodes(p);
            remember(p);
            have_start |= p == start;
            have_end |= p == end;
            p = row.direct && p->props ? reset(std::true_type{}, p, row)
                                       : reset(std::false_type{}, p, row);
        }
        if (!have_start || !have_end) return nullptr;
        std::priority_queue<Pending> open;
        int ordinal = 0;
        const auto& initial = nodes(start);
        const int behind = int(std::lrint(start_away));
        initial.weight.store(w, start, behind);
        open.push({behind, ordinal++, start});
        Object* best = nullptr;
        float closest = distance(initial.position.location(w, start), finish);
        while (!open.empty()) {
            const auto next = open.top();
            open.pop();
            auto* from = next.node;
            const auto& source = nodes(from);
            if (source.visited.flag(w, from)) continue;
            remember(from);
            source.visited.set_flag(w, from, true);
            if (source.endpoint.flag(w, from)) {
                best = from;
                break;
            }
            if (partial) {
                const auto d = distance(source.position.location(w, from), finish);
                if (d < closest) {
                    closest = d;
                    best = from;
                }
            }
            auto* prev = source.previous.link(w, from);
            const auto& prior = prev ? nodes(prev) : source;
            Leaving leaving{prev, from, prior, source, !slow && !search_slow};
            const auto links = source.paths(from);
            for (int i = 0, n = links.array().num; i < n; ++i) {
                auto* spec = links.element(i).object();
                const auto& edge = specs(spec);
                auto* to = edge.target(spec);
                if (!to) continue;
                const auto& target = nodes(to);
                if (target.visited.flag(w, to)) continue;
                const int weight = next.weight +
                    (edge.direct && target.direct && spec->props && to->props
                         ? travel.cost<true>(spec, edge, leaving, to, target)
                         : travel.cost(spec, edge, leaving, to, target));
                if (weight > max_length || weight >= target.weight.number(w, to)) continue;
                remember(to);
                target.weight.store(w, to, weight);
                target.previous.set_link(w, to, from);
                open.push({weight, ordinal++, to});
            }
        }
        return best;
    };
    Object* best = nullptr;
#ifndef __vita__
    static const bool check = std::getenv("ME_CHECK_PATH") || std::getenv("ME_CHECK_TRAVEL");
    if (check && !me_path_slow) {
        struct Count {
            unsigned long long searches = 0;
            ~Count() { std::fprintf(stderr, "ME_CHECK_TRAVEL searches=%llu\n", searches); }
        };
        static thread_local Count count;
        ++count.searches;
        // Only scalar node fields change in the search. Save even endpoints
        // reached by a link outside the world's navigation list.
        struct Copy { std::vector<uint8_t> before, after; };
        std::unordered_map<Object*, Copy> copies;
        auto* expected = search(true, [&](Object* o) {
            if (o->props && copies.try_emplace(o).second)
                copies[o].before.assign(o->props, o->props + o->props_size);
        });
        for (auto& [o, copy] : copies) {
            copy.after.assign(o->props, o->props + o->props_size);
            std::memcpy(o->props, copy.before.data(), copy.before.size());
        }
        best = search(false, [&](Object* o) {
            if (o->props && !copies.count(o)) throw VmError{"unexpected path write"};
        });
        if (best != expected) throw VmError{"path result mismatch"};
        for (auto& [o, copy] : copies)
            if (std::memcmp(o->props, copy.after.data(), copy.after.size()))
                throw VmError{"path node mismatch: " + o->path()};
    } else
#endif
        best = search(me_path_slow, [](Object*) {});
    if (!best) return nullptr;
    int count = 0;
    for (auto* p = best; p != start; ++count) {
        auto* prev = w.get_object(p, "previousPath");
        if (!prev) return nullptr;
        w.set_object(prev, "nextOrdered", p);
        p = prev;
    }
    std::vector<Object*> route;
    for (auto* node = w.get_object(start, "nextOrdered"); node && int(route.size()) < count;
         node = w.get_object(node, "nextOrdered")) route.push_back(node);
    auto* first = first_node(w, bot, pawn, start, route, start_away, rays);
    if (first == start) route.insert(route.begin(), start);
    else route.erase(route.begin(), std::find(route.begin(), route.end(), first));
    array_resize(cache, int(route.size()), sizeof(Object*));
    std::memcpy(cache.data, route.data(), route.size() * sizeof(Object*));
    for (auto* node : route) note_reference(bot, node);
    w.set_object(bot, "RouteGoal", best);
    w.set_float(bot, "RouteDist", float(integer(w, best, "visitedWeight")) + end_away);
    trim_route(w, bot, pawn, rays);
    auto** points = static_cast<Object**>(cache.data);
    if (cache.num > 1)
        w.set_float(pawn, "NextPathRadius", float(integer(w, reach_spec(points[0], points[1]), "CollisionRadius")));
    return cache.num ? points[0] : nullptr;
}

template<bool toward>
void td_find_path(Vm& vm, Frame& f, Object* bot, uint8_t* result) {
    Object* target = nullptr;
    Vec3 goal{};
    if (toward) {
        target = vm.get_object(f);
        vm.get_bool(f);  // bWeightDetours is not used by TdAIController.
        if (target) goal = vm.world->get_vec(target, "Location");
    } else {
        vm.get_struct(f, &goal, sizeof goal);
    }
    int length = vm.get_int(f);
    if (!vm.last_parm_given()) length = 0;
    bool partial = vm.get_bool(f);
    if (!vm.last_parm_given()) partial = true;
    vm.finish(f);
    auto& w = *vm.world;
    auto* pawn = w.get_object(bot, "Pawn");
    Object* move = nullptr;
    if (toward && target && me_is_helicopter(w, pawn)) move = me_helicopter_find_path(w, pawn, target);
    else if (!toward || target) move = find_path(w, bot, target, goal, length, partial);
    if (result) put_object(result, move);
}

}  // namespace

// 011E9550.
void me_update_route_distance(World& w, Object* bot) {
    auto* pawn = w.get_object(bot, "Pawn");
    if (!pawn) return;
    auto* goal = w.get_object(bot, "MoveGoal");
    auto at = w.get_vec(pawn, "Location");
    const auto cache = apt::property(bot, "RouteCache");
    const int count = cache.array().num;
    bool special = false;
    float length = 0.f;
    for (int i = 0; i < count; ++i) {
        auto* node = cache.element(i).object();
        if (!node) continue;
        special |= w.get_bool(node, "bIsSpecialMove");
        const auto to = w.get_vec(node, "Location");
        length += distance_xy(at, to);
        at = to;
    }
    if (goal && !count) length += distance_xy(at, w.get_vec(goal, "Location"));
    if (!goal) {
        const auto point = w.get_vec(bot, "MovePoint");
        if (point.x || point.y || point.z) length += distance_xy(at, point);
    }
    w.set_float(bot, "fCurrentRouteDistance", length);
    w.set_bool(bot, "bCurrentRouteContainsMoves", special);
}

namespace {

void td_update_distance(Vm& vm, Frame& f, Object* bot, uint8_t*) {
    vm.finish(f);
    me_update_route_distance(*vm.world, bot);
}

// 011EE920 and 011EF480: release just the node we have reached. The
// caller in SubAction_MoveToGoal consumes bSkipPathFind on its next pass.
void advance_route(World& w, Object* bot, Object* pawn) {
    auto& route = object_array(w, bot, "RouteCache");
    if (route.num < 1 || (route.num == 1 && w.get_object(bot, "MoveGoal")) ||
        w.get_byte(pawn, "MovementState") == 16) return;
    auto** nodes = static_cast<Object**>(route.data);
    auto* head = nodes[0];
    if (!head || !w.is_live(head)) return;
    me_set_bot_anchor(w, pawn, head);
    w.set_bool(bot, "bSkipPathFind", true);
    w.set_bool(pawn, "bForceKeepAnchor", true);
    path_usage(w, head, bot, false);
    std::memmove(nodes, nodes + 1, (route.num - 1) * sizeof(Object*));
    array_resize(route, route.num - 1, sizeof(Object*));
    w.set_bool(pawn, "bRunPastNode", false);
    if (auto* previous = w.get_object(bot, "MoveTarget"))
        w.set_object(bot, "OldMoveTarget", previous);
    w.set_object(bot, "MoveTarget", route.num ? static_cast<Object**>(route.data)[0] : nullptr);
}

float move_timeout(World& w, Object* bot, Object* pawn, Vec3 point) {
    float timeout = .5f;
    const float speed = w.get_float(pawn, "DesiredSpeed") * w.get_float(pawn, "GroundSpeed");
    if (speed > 0.f) {
        const float fraction = w.get_bool(pawn, "bIsCrouched") ? w.get_float(pawn, "CrouchedPct") :
            w.get_bool(pawn, "bIsWalking") ? w.get_float(pawn, "WalkingPct") : 1.f;
        const float factor = fraction > 0.f ? std::max(2.f, 1.f / fraction) : 2.f;
        timeout += distance(w.get_vec(pawn, "Location"), point) * factor / (.6f * speed);
    }
    if (w.get_bool(bot, "bPreparingMove") && w.get_object(bot, "PendingMover")) timeout += 2.f;
    return w.get_bool(pawn, "bIsSlowWalking") ? 2.f * timeout : timeout;
}

void stride_along(World& w, Object* bot, Object* pawn, Vec3 forward, int turn, float dt) {
    const MeBotStride stride{
        w.get_float(pawn, "AnimationWalkSpeed"), w.get_float(pawn, "AnimationRunSpeed"),
        w.get_float(pawn, "StandToWalk"), w.get_float(pawn, "WalkToRun"), w.get_float(pawn, "RunToWalk"),
        w.get_bool(pawn, "bIsWalking"), w.get_bool(pawn, "bIsSlowWalking"), w.get_bool(bot, "bUseMomentum")
    };
    w.set_vec(pawn, "Acceleration", stride.acceleration(forward, w.get_vec(pawn, "Velocity"), turn, dt));
}

bool can_do_move(World& w, Object* pawn, uint8_t move) {
    bool can = false;
    w.event_parms(pawn, "CanDoMove", [&](Function* fn, uint8_t* args) {
        args[fn->find_prop(names().make("NewMove"))->offset] = move;
    }, [&](Function* fn, const uint8_t* args) {
        can = bool_get(fn->return_prop, args + fn->return_prop->offset);
    });
    return can;
}

void set_move(World& w, Object* pawn, uint8_t move) {
    w.event_parms(pawn, "SetMove", [&](Function* fn, uint8_t* args) {
        args[fn->find_prop(names().make("NewMove"))->offset] = move;
    });
}

void aim_move(World& w, Object* pawn, int move, const char* event, Vec3 point) {
    const auto moves = apt::property(pawn, "Moves");
    if (moves.array().num <= move) return;
    w.event_parms(moves.element(move).object(), event, [&](Function* fn, uint8_t* args) {
        for (auto* p : fn->own_props)
            if ((p->prop_flags & CPF_Parm) && p->pk == PropKind::Struct)
                std::memcpy(args + p->offset, &point, sizeof point);
    });
}

// 01237600. A policeman does not go from rest to his speed: an animation
// that carries him starts the walk (42) or the run (43), and turns him on the
// spot first (45) when there is no room for it.
bool start_moving(World& w, Object* bot, Object* pawn, Vec3 delta, float away) {
    if (w.get_byte(pawn, "MovementState") != 1 || away <= 10.f) return false;
    const bool idle = !w.get_byte(pawn, "CurrentWalkingState");
    if (w.get_bool(pawn, "bIsWalking")) {
        if (w.get_bool(pawn, "bIsCrouched") || !idle || !can_do_move(w, pawn, 42)) return false;
        set_move(w, pawn, 42);
        return true;
    }
    const auto velocity = w.get_vec(pawn, "Velocity");
    const float speed = distance_xy({}, velocity);
    const bool standing = idle || speed < 1.e-8f;
    const auto& math = UeMath::get();
    const int yaw = w.get_rot(pawn, "Rotation").yaw;
    const Vec3 dir = direction({}, delta);
    const bool facing = dir.x * math.cos_u(yaw) + dir.y * math.sin_u(yaw) > .95f;
    if (!standing && (speed > w.get_float(pawn, "AnimationWalkSpeed") + 5.f || facing ||
                      std::abs(integer(w, pawn, "CurrentRotationSpeed")) >= integer(w, pawn, "MaxRotationSpeed")))
        return false;
    const float now = w.get_float(w.world_info(), "TimeSeconds");
    const auto at = w.get_vec(pawn, "Location");
    if (can_do_move(w, pawn, 43)) {
        set_move(w, pawn, 43);
        w.set_float(pawn, "StartedRunningTimeStamp", now);
        return true;
    }
    if (!facing && standing) {
        aim_move(w, pawn, 45, "SetFocusPoint", {at.x + delta.x, at.y + delta.y, at.z + delta.z});
        if (w.get_byte(pawn, "MovementState") == 1 && can_do_move(w, pawn, 45)) {
            set_move(w, pawn, 45);
            return true;
        }
    } else if (!facing && now - w.get_float(pawn, "StartedRunningTimeStamp") > .5f) {
        if (can_do_move(w, pawn, 41)) {
            set_move(w, pawn, 41);
            return true;
        }
        const auto acceleration = w.get_vec(pawn, "Acceleration");
        w.set_vec(pawn, "Velocity", {});
        w.set_vec(pawn, "Acceleration", {});
        aim_move(w, pawn, 45, "SetFocusPoint", {at.x + dir.x * 300.f, at.y + dir.y * 300.f, at.z});
        if (w.get_byte(pawn, "MovementState") == 1 && can_do_move(w, pawn, 45)) {
            set_move(w, pawn, 45);
            return true;
        }
        w.set_vec(pawn, "Velocity", velocity);
        w.set_vec(pawn, "Acceleration", acceleration);
    }
    w.set_float(pawn, "StartedRunningTimeStamp", now);
    return false;
}

// 01237BA0. The run into the last point of an order ends with a stop (41)
// that begins one stopping distance ahead of it.
bool stop_moving(World& w, Object* bot, Object* pawn, Vec3 delta, float away) {
    if (w.get_byte(pawn, "MovementState") != 1 || away <= 10.f || w.get_bool(bot, "IsMovingToCover") ||
        !w.get_bool(bot, "HaltAfterMoveToGoal") ||
        distance_xy({}, w.get_vec(pawn, "Velocity")) <= w.get_float(pawn, "AnimationWalkSpeed") - 15.f) return false;
    const auto at = w.get_vec(pawn, "Location");
    const Vec3 point{at.x + delta.x, at.y + delta.y, at.z + delta.z};
    auto* goal = w.get_object(bot, "MoveGoal");
    const float off = distance_xy(point, w.get_vec(bot, "MovePoint"));
    if ((!goal || w.get_object(bot, "MoveTarget") != goal) && off * off >= 10.f) return false;
    bool ready = false;
    w.event_parms(bot, "PreStopMove", {}, [&](Function* fn, const uint8_t* args) {
        ready = bool_get(fn->return_prop, args + fn->return_prop->offset);
    });
    if (!ready) return false;
    aim_move(w, pawn, 41, "SetMoveDestination", point);
    if (!can_do_move(w, pawn, 41)) return false;
    set_move(w, pawn, 41);
    return true;
}

void steer(World& w, Object* bot, Object* pawn, Vec3 toward, float dt) {
    const auto state = w.get_byte(pawn, "MovementState");
    auto rotation = w.get_rot(pawn, "Rotation");
    int delta = integer(w, pawn, "DeltaRotation");
    if (state == 42 || state == 43) {
        // A start animation owns the heading.
        set_int(w, pawn, "CurrentRotationSpeed", 0);
    } else {
        MeBotTurn turn{
            integer(w, pawn, "MaxRotationSpeed"), integer(w, pawn, "DiffForMaxRotationSpeed"),
            integer(w, pawn, "MinRotationAcceleration"), integer(w, pawn, "MaxRotationAcceleration"),
            integer(w, pawn, "RotationSpeedDiffForMaxAcceleration"), integer(w, pawn, "TurnFrictionTweak"),
            integer(w, pawn, "CurrentRotationSpeed"), delta, w.get_float(pawn, "SavedRotationTime")
        };
        auto before = w.get_vec(pawn, "DirectionOfMovement");
        rotation.yaw = turn.advance(MeBotTurn::yaw_of(before), MeBotTurn::yaw_of(toward), dt);
        rotation.pitch = rotation.roll = 0;
        delta = turn.delta;
        w.set_float(pawn, "SavedRotationTime", turn.remaining);
        set_int(w, pawn, "CurrentRotationSpeed", turn.speed);
        set_int(w, pawn, "DeltaRotation", delta);
        w.set_rot(pawn, "Rotation", rotation);
        w.set_rot(pawn, "DesiredRotation", rotation);
        if (state == 1) set_int(w, pawn, "LegRotation", rotation.yaw);
    }
    const auto& math = UeMath::get();
    const Vec3 forward{math.cos_u(rotation.yaw), math.sin_u(rotation.yaw), 0.f};
    w.set_vec(pawn, "DirectionOfMovement", forward);
    stride_along(w, bot, pawn, forward, delta, dt);
}

// 011E7FD0. The first leg starts at the saved position.
Vec3 leg_start(World& w, Object* bot, Object* pawn) {
    auto* anchor = w.get_object(pawn, "Anchor");
    return !anchor || w.get_bool(bot, "bFirstDestination") ? w.get_vec(bot, "StartingLocation")
                                                           : w.get_vec(anchor, "Location");
}

Object* route_node(World& w, Object* bot, int i) {
    const auto& route = object_array(w, bot, "RouteCache");
    return i < route.num ? static_cast<Object**>(route.data)[i] : nullptr;
}

int leg_radius(World& w, Object* bot) {
    auto* path = w.get_object(bot, "CurrentPath");
    return path ? integer(w, path, "CollisionRadius") : 0;
}

// 012349E0. The place he steers to, ahead of him on the current leg.
// Special reaches and precise adjustments have their own steering.
Vec3 path_aim(World& w, Object* bot, Object* pawn, Vec3 at, Vec3 point, Object* goal) {
    const auto state = w.get_byte(pawn, "MovementState");
    if (!goal || !apt::is_a(goal, "PathNode") || (state != 1 && state != 42 && state != 43) ||
        w.get_bool(bot, "bWaitForRotation") || w.get_bool(bot, "bIsWalkingToNode") ||
        (!w.get_object(pawn, "Anchor") && !w.get_bool(bot, "bFirstMoveTowards"))) return point;
    Vec3 from = leg_start(w, bot, pawn);
    if (from.x == point.x && from.y == point.y && from.z == point.z) from = at;
    const int radius = leg_radius(w, bot), look = integer(w, pawn, "MaxLookAhead");
    const float speed = w.get_float(pawn, "VelocityMagnitude2D"), run = w.get_float(pawn, "AnimationRunSpeed");
    auto aim = me_bot_path_aim(at, from, point, radius, look, speed, run);
    auto* head = route_node(w, bot, 0);
    if (aim.x == point.x && aim.y == point.y &&
        (w.get_bool(pawn, "bRunPastNode") ||
         (head && !w.get_bool(head, "bIsSkippable") && w.get_bool(head, "bNeedsVelocityToTrigger")))) {
        // He runs through this node: the aim stays as far ahead, beyond it.
        const Vec3 u = direction({from.x, from.y, 0}, {point.x, point.y, 0});
        const float past = me_bot_look_ahead(radius, look, speed, run) - distance(at, point);
        aim = {point.x + past * u.x, point.y + past * u.y, point.z};
    }
    return aim;
}

// 011EE920. The last point of an order is never skipped.
bool can_skip_node(World& w, Object* bot, Object* pawn, bool marked) {
    if (w.get_byte(pawn, "MovementState") == 16) return false;
    const int count = object_array(w, bot, "RouteCache").num;
    if (marked) {
        auto *head = route_node(w, bot, 0), *next = route_node(w, bot, 1);
        auto* path = next ? reach_spec(head, next) : nullptr;
        if (path && apt::is_a(path, "TdReachSpec") && !w.get_bool(path, "bIsSkippable")) return false;
        if (!head || !w.get_bool(head, "bIsSkippable") || (next && !w.get_bool(next, "bIsSkippable"))) return false;
    }
    return count + !w.get_object(bot, "MoveGoal") > 1;
}

// 012347C0 and 01234D10. A running policeman turns to the next node of his
// route before he reaches this one, as early as his look-ahead allows.
bool pass_node(World& w, Object* bot, Object* pawn, Vec3 at, Vec3 point, float away) {
    const auto velocity = w.get_vec(pawn, "Velocity");
    const float speed = w.get_float(pawn, "VelocityMagnitude2D"), run = w.get_float(pawn, "AnimationRunSpeed");
    const int look = integer(w, pawn, "MaxLookAhead"), count = object_array(w, bot, "RouteCache").num;
    if (!(run > 0.f)) return false;
    auto *head = route_node(w, bot, 0), *next = route_node(w, bot, 1);
    const bool first = w.get_bool(bot, "bFirstMoveTowards");
    Vec3 from = leg_start(w, bot, pawn);
    if (first && can_skip_node(w, bot, pawn, true) && away < std::max(0.f, look / run * speed)) {
        const Vec3 leg{point.x - from.x, point.y - from.y, point.z - from.z};
        auto* target = w.get_object(bot, "MoveTarget");
        if (w.get_byte(pawn, "CurrentWalkingState") == 4 && away < 100.f &&
            target != w.get_object(bot, "OldMoveTarget") && target != next) {
            const Vec3 a = direction(point, next ? w.get_vec(next, "Location") : w.get_vec(bot, "MovePoint"));
            const Vec3 b = direction({}, leg);
            if (a.x * b.x + a.y * b.y + a.z * b.z < .9f) {
                w.set_bool(pawn, "bRunPastNode", true);
                return false;
            }
        }
        if (velocity.x * leg.x + velocity.y * leg.y + velocity.z * leg.z > 0.f) {
            advance_route(w, bot, pawn);
            return true;
        }
    }
    if (!first && !w.get_object(pawn, "Anchor")) return false;
    const bool stop_ahead = next && !w.get_bool(next, "bIsSkippable");
    if (stop_ahead && away > 400.f) return false;
    if (from.x == point.x && from.y == point.y && from.z == point.z) from = at;
    const Vec3 u = direction({from.x, from.y, 0}, {point.x, point.y, 0});
    const float left = distance_xy(from, point) - ((at.x - from.x) * u.x + (at.y - from.y) * u.y);
    if (!(left < me_bot_look_ahead(leg_radius(w, bot), look, speed, run)) || w.get_bool(bot, "bIsWalkingToNode") ||
        !(velocity.x * u.x + velocity.y * u.y > 0.f)) return false;
    auto* path = w.get_object(bot, "CurrentPath");
    if ((path && (integer(w, path, "reachFlags") & 8) && at.z - point.z >= 150.f) ||
        !can_skip_node(w, bot, pawn, false) || w.get_bool(pawn, "bRunPastNode") ||
        (!stop_ahead && head && !w.get_bool(head, "bIsSkippable"))) return false;
    if (count == 1 && !w.get_object(bot, "MoveGoal")) w.set_bool(bot, "bSkipReachableTest", true);
    advance_route(w, bot, pawn);
    return true;
}

Vec3 minus(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
float dot(Vec3 a, Vec3 b) { return (a.z*b.z + a.y*b.y) + a.x*b.x; }

// 011ED320. He must walk to node i of his route, because the next one is a jump or a vault that wants a straight run.
bool forced_to_walk(World& w, Object* bot, int i) {
    auto *node = route_node(w, bot, i), *next = route_node(w, bot, i + 1);
    if (!node) return false;
    auto *pawn = w.get_object(bot, "Pawn"), *body = w.get_object(bot, "myPawn");
    const auto place = [&](Object* o) { return w.get_vec(o, "Location"); };
    const Vec3 leg = i ? minus(place(node), place(route_node(w, bot, i - 1))) : minus(w.get_vec(bot, "Destination"), place(pawn));
    const float length = exact_length(leg);
    if (!(length < 500.f)) return false;
    if (apt::is_a(node, "TdMoveNode_GrabHeave")) return true;
    if (!next || !w.get_bool(next, "bNeedsVelocityToTrigger")) return false;
    if (apt::is_a(next, "TdMoveNode") && w.get_bool(next, "bForceWalkToStartNode")) return true;
    const auto walking = w.get_byte(body, "CurrentWalkingState");
    // The PC reads a third node even when the route has two.
    if (auto* third = route_node(w, bot, 2); !i && walking == 4 && third) {
        const Vec3 heading = w.get_vec(body, "DirectionOfMovement");
        if (dot(heading, me_safe_normal(minus(place(next), place(pawn)), true)) > .94f &&
            dot(heading, me_safe_normal(minus(place(third), place(next)), true)) > .94f) return false;
    }
    const Vec3 after = minus(place(next), place(node));
    const float after_length = exact_length(after), a = 1.f / length, b = 1.f / after_length;
    const float cosine = dot({b*after.x, b*after.y, b*after.z}, {a*leg.x, a*leg.y, a*leg.z});
    if (!i && ((length < 300.f && walking != 4 && cosine < .7f) || (length < 400.f && !walking && cosine < .2f))) return true;
    return short_run(cosine, after_length);
}

void td_forced_walk(Vm& vm, Frame& f, Object* bot, uint8_t* result) {
    const int offset = vm.get_int(f);
    vm.finish(f);
    if (result) put_bool(result, forced_to_walk(*vm.world, bot, offset));
}

// Ordinary walking path through ATdBotPawn::moveToward (01238760).
bool walk_toward(World& w, Object* bot, Object* pawn, Vec3 point, Object* goal) {
    const float dt = w.get_float(pawn, "ThisTick");
    if (dt < 1.e-6f || !w.get_object(pawn, "Controller") || w.get_bool(pawn, "bAIIgnoreMoveInput")) return false;
    if (w.get_bool(bot, "bForceMoveTowardToReturn")) {
        w.set_bool(bot, "bForceMoveTowardToReturn", false);
        return true;
    }
    if (w.get_bool(bot, "bMoveJustFinished")) {
        w.set_bool(bot, "bMoveJustFinished", false);
        advance_route(w, bot, pawn);
        return true;
    }
    if (w.get_bool(pawn, "bHasStoppedAtFinalGoal")) {
        w.set_bool(pawn, "bHasStoppedAtFinalGoal", false);
        w.set_bool(bot, "bStopMoveToGoal", true);
        return true;
    }
    if (w.get_bool(bot, "bClearFirstMoveTowards")) {
        w.set_bool(bot, "bFirstMoveTowards", false);
        w.set_bool(bot, "bClearFirstMoveTowards", false);
    } else if (w.get_bool(bot, "bFirstMoveTowards")) {
        w.set_bool(bot, "bClearFirstMoveTowards", true);
    }
    if (w.get_byte(pawn, "Physics") != 1) return false;
    const auto at = w.get_vec(pawn, "Location");
    const Vec3 delta{point.x - at.x, point.y - at.y, point.z - at.z};
    const float away = distance(at, point);
    if (away < .0001f) return true;
    const bool adjusting = w.get_bool(bot, "bAdjusting");
    const auto aim = adjusting ? point : path_aim(w, bot, pawn, at, point, goal);
    w.set_vec(pawn, "aimPos", aim);
    if (start_moving(w, bot, pawn, delta, away)) return false;
    if (stop_moving(w, bot, pawn, delta, away)) return true;
    const auto state = w.get_byte(pawn, "MovementState");
    if (!w.get_bool(pawn, "bRunPastNode") && state == 1 &&
        (goal ? me_bot_reached_destination(w, pawn, goal) : reached(w, pawn, point, nullptr))) {
        w.set_vec(pawn, "Acceleration", {});
        if (!adjusting && goal) advance_route(w, bot, pawn);
        return true;
    }
    if (state == 1 && !adjusting && goal && pass_node(w, bot, pawn, at, point, away)) return true;
    steer(w, bot, pawn, direction(at, aim), dt);
    if (adjusting || !goal || !apt::is_a(goal, "Pawn")) return false;
    return away < actor_shape(w, pawn).half_extent.x + actor_shape(w, goal).half_extent.x +
                      .8f * w.get_float(pawn, "MeleeRange");
}

template<bool toward>
bool poll_move(World& w, Object* bot, float dt) {
    auto* pawn = w.get_object(bot, "Pawn");
    auto* goal = toward ? w.get_object(bot, "MoveTarget") : nullptr;
    if (!w.is_live(pawn) || (toward && !w.is_live(goal))) return true;
    // 00FA36C4 (PollMoveTo) only reads the timer. 00EFAD60 or
    // TickSpecial in PHYS_None owns the countdown.
    const float left = w.get_float(bot, "MoveTimer");
    if (left < 0.f && w.get_byte(pawn, "Physics") != 2) return true;
    if (toward && w.get_bool(bot, "bPreparingMove")) return false;
    if (w.get_bool(bot, "bAdjusting")) {
        if (!walk_toward(w, bot, pawn, w.get_vec(bot, "AdjustLoc"), nullptr)) return false;
        w.set_bool(bot, "bAdjusting", false);
    }
    const Vec3 target = toward ? w.get_vec(goal, "Location") : w.get_vec(bot, "Destination");
    if (toward) w.set_vec(bot, "Destination", target);
    return walk_toward(w, bot, pawn, target, goal);
}

// The speed that a runner needs at the end of a roof, and where he must have it. ATdAIController::ShouldForceSpeed (0x011ecc20) and
// GetForcedSpeed (0x011ece30) look in the same order: the link to the target, the first link of the route, the node of a move.
struct Takeoff {
    Vec3 at{};
    float speed = 0;
};

// UTdReachSpec::vf_144 (0x01239f90): the link goes down by a fall. The links of a move say no (0x0123db80).
bool falls_down(Object* spec) {
    return spec && apt::is_a(spec, "TdReachSpec") && !apt::is_a(spec, "TdMoveReachSpec") && (apt::property(spec, "reachFlags").as<int32_t>(PropKind::Int) & 8);
}

// UTdReachSpec::vf_148 (0x0123b7f0): he covers what is left after the edge in the time of the fall.
Takeoff off_the_edge(World& w, Object* spec, float gravity) {
    const Vec3 a = w.get_vec(w.get_object(spec, "Start"), "Location"), b = w.get_vec(endpoint(spec), "Location");
    const float twice = float((long double)(a.z - (long double)b.z) * -2);
    const float seconds = float(std::sqrt((long double)twice / gravity));
    const long double x = (long double)b.x - a.x, y = (long double)b.y - a.y;
    const long double root = std::sqrt(y*y + x*x);
    const float span = float(root), edge = w.get_float(spec, "DropOffDistance");
    Vec3 way{float(x), float(y), 0};
    if (root > 1) {
        const float k = 1.f / span;
        way = {k*way.x, way.y*k, 0};
    }
    return {{a.x + edge*way.x, a.y + way.y*edge, edge*way.z + a.z}, (span - edge) / seconds};
}

std::optional<Takeoff> takeoff(World& w, Object* bot, Object* pawn, float gravity) {
    if (!bot || !w.get_bool(pawn, "bCanDoTakedownMoves") || w.get_byte(pawn, "Physics") != 1) return {};
    const auto route = apt::property(bot, "RouteCache");
    const int count = route.array().num;
    if (!count) return {};
    if (auto* path = w.get_object(bot, "CurrentPath"); path && apt::is_a(path, "TdReachSpec")) {
        const auto flat = [](Vec3 a, Vec3 b) {
            const long double x = (long double)a.x - b.x, y = (long double)a.y - b.y;
            return std::sqrt(x*x + y*y);
        };
        const Vec3 start = w.get_vec(w.get_object(path, "Start"), "Location");
        if (flat(w.get_vec(pawn, "Location"), start) - flat(start, w.get_vec(endpoint(path), "Location")) + w.get_float(path, "DropOffDistance") > 200) return {};
    }
    const int state = w.get_byte(pawn, "MovementState");
    if (state == 43 || state == 42 || state == 20) return {};
    auto *anchor = w.get_object(pawn, "Anchor"), *target = w.get_object(bot, "MoveTarget");
    if (anchor && target != anchor)
        if (auto* spec = reach_spec(anchor, target && apt::is_a(target, "NavigationPoint") ? target : nullptr); falls_down(spec))
            return off_the_edge(w, spec, gravity);
    auto *node = route.element(0).object(), *next = count > 1 ? route.element(1).object() : nullptr;
    if (auto* spec = next ? reach_spec(node, next) : nullptr; falls_down(spec)) return off_the_edge(w, spec, gravity);
    // The nodes with a speed: slot 0x36c says yes in 0x01239fa0, 0x012411f0 and 0x01241110, and slot 0x370 gives ForcedSpeed.
    if (!node || !next || !(apt::is_a(node, "TdJumpNode") || apt::is_a(node, "TdMoveNode_WallRun") || apt::is_a(node, "TdMoveNode_Vault")) ||
        w.get_object(node, "Destination") != next) return {};
    return Takeoff{w.get_vec(node, "Location"), w.get_float(node, "ForcedSpeed")};
}

// 0x01232570: slow, fast, slow between two speeds.
float ease(float now, float start, float end, float from, float to) {
    const float t = (now - start) / (end - start), middle = (to - from)*.5f + from;
    if (t - .5f >= 0.f) {
        const float u = (t - .5f)*2.f;
        return middle - (to - middle)*(u - 2.f)*u;
    }
    return (middle - from)*(t*2.f)*(t*2.f) + from;
}

template<bool toward>
void start_move(Vm& vm, Object* bot, Object* pawn, Object* goal, Vec3 target, Object* focus,
                float offset, bool strafe) {
    auto& w = *vm.world;
    w.set_float(pawn, "DesiredSpeed", w.get_float(pawn, "MaxDesiredSpeed"));
    w.set_bool(pawn, "bReducedSpeed", false);
    w.set_bool(bot, "bAdjusting", false);
    w.set_bool(bot, "bAdvancedTactics", false);
    w.set_object(bot, "MoveTarget", goal);
    w.set_vec(bot, "Destination", target);
    w.set_vec(bot, "AdjustLoc", target);
    w.set_float(pawn, "DestinationOffset", offset);
    w.set_float(pawn, "NextPathRadius", 0.f);
    auto* path = toward ? reach_spec(w.get_object(pawn, "Anchor"), goal) : nullptr;
    w.set_object(bot, "CurrentPath", path);
    Object* next = nullptr;
    if (path) {
        const auto route = apt::property(bot, "RouteCache");
        if (route.array().num > 1 && route.element(0).object() == goal)
            next = reach_spec(goal, route.element(1).object());
        w.set_vec(bot, "CurrentPathDir", direction(w.get_vec(w.get_object(pawn, "Anchor"), "Location"), target));
    }
    w.set_object(bot, "NextRoutePath", next);
    if (!w.get_bool(bot, "bIgnoreMovementFocus")) {
        w.set_object(bot, "Focus", focus ? focus : goal);
        if (!focus && !goal) w.set_vec(bot, "FocalPoint", target);
    }
    if (strafe && w.get_bool(pawn, "bCanStrafe")) w.set_bool(bot, "bAdvancedTactics", true);
    const float timeout = toward && apt::is_a(goal, "Pawn") ? 1.2f : move_timeout(w, bot, pawn, target);
    w.set_float(bot, "MoveTimer", timeout);
    if (path && apt::is_a(path, "TdReachSpec"))
        me_prepare_bot_path(w, bot, pawn, path, goal);
    auto& sf = vm.state_of(bot);
    sf.latent_id = toward ? 503 : 501;
    sf.latent = [&w, bot](float dt) { return poll_move<toward>(w, bot, dt); };
    if (!toward || !w.get_bool(bot, "bPreparingMove")) walk_toward(w, bot, pawn, target, goal);
}

void td_move_to(Vm& vm, Frame& f, Object* bot, uint8_t*) {
    Vec3 dest{};
    vm.get_struct(f, &dest, sizeof dest);
    auto* focus = vm.get_object(f);
    const bool walk = vm.get_bool(f);
    const bool supplied = vm.last_parm_given();
    vm.finish(f);
    auto& w = *vm.world;
    auto* pawn = w.get_object(bot, "Pawn");
    if (!w.is_live(pawn)) return;
    if (supplied && walk != w.get_bool(pawn, "bIsWalking"))
        w.event_parms(pawn, "SetWalking", [&](Function* fn, uint8_t* args) {
            for (auto* p : fn->own_props)
                if ((p->prop_flags & CPF_Parm) && !(p->prop_flags & CPF_ReturnParm) && p->pk == PropKind::Bool)
                    bool_set(p, args + p->offset, walk);
        });
    start_move<false>(vm, bot, pawn, nullptr, dest, focus, 0.f, false);
}

void td_controller_move_to(Vm& vm, Frame& f, Object* bot, uint8_t* result) {
    // 011E7DA0 runs both script callbacks before execMoveTo reads its arguments.
    auto& w = *vm.world;
    w.event(bot, "ClearMovementFlags");
    w.event(bot, "ClearRouteCache");
    w.set_bool(bot, "bFirstDestination", true);
    if (auto* pawn = w.get_object(bot, "Pawn"))
        w.set_vec(bot, "StartingLocation", w.get_vec(pawn, "Location"));
    td_move_to(vm, f, bot, result);
}

}  // namespace

namespace {

// 011FA870. The way round that keeps the side the animation turns to.
int turn_left_to_do(int yaw, int before) {
    const int turn = MeBotTurn::wrap(yaw), side = (before > 0) - (before < 0);
    if (std::abs(turn) <= 0x4000 || side == (turn > 0) - (turn < 0)) return turn;
    return turn + (turn >= 0 ? -65536 : 65536);
}

// 011E9710 with the 70 of EnoughSpaceForStartMove. The PC takes the cosine of
// 70 radians, and compares the next leg with the way back: a straight route
// counts as far as its first node only.
float remaining_path(World& w, Object* bot) {
    const auto& route = object_array(w, bot, "RouteCache");
    auto** nodes = static_cast<Object**>(route.data);
    const Vec3 at = w.get_vec(w.get_object(bot, "Pawn"), "Location"), end = w.get_vec(bot, "MovePoint");
    auto* goal = w.get_object(bot, "MoveGoal");
    const bool point = end.x || end.y || end.z;
    if (!route.num) return goal ? distance_xy(at, w.get_vec(goal, "Location")) : point ? distance_xy(at, end) : 0.f;
    float length = 0.f;
    Vec3 from = at, before{};
    for (int i = 0; i <= route.num; ++i) {
        if (i == route.num && (goal || !point)) break;
        const Vec3 to = i == route.num ? end : w.get_vec(nodes[i], "Location");
        if (i) {
            const float leg = distance(from, to), last = distance(from, before);
            const float scale = leg > 1.e-4f && last > 1.e-4f ? 1.f / (leg * last) : 0.f;
            const float same = ((to.x - from.x) * (before.x - from.x) + (to.y - from.y) * (before.y - from.y) +
                                (to.z - from.z) * (before.z - from.z)) * scale;
            if (same < .6333192f) break;
        }
        length += distance_xy(from, to);
        if (i < route.num && w.get_bool(nodes[i], "bIsSpecialMove")) break;
        before = from;
        from = to;
    }
    return length;
}

void td_enough_space(Vm& vm, Frame& f, Object* bot, uint8_t* result) {
    const float needed = vm.get_float(f);
    vm.finish(f);
    if (result) put_bool(result, remaining_path(*vm.world, bot) > needed);
}

}  // namespace

void me_tick_bot_gait(World& w, Object* pawn, Object* move, float dt) {
    auto* bot = w.get_object(pawn, "myController");
    const auto state = w.get_byte(pawn, "MovementState");
    const char *clock = "TimeIntoRotation", *length = "RotationTime";
    if (state == 41) {
        // 011FDFD0. Until his foot is in place, he goes on as he was.
        if (!w.get_bool(move, "bStopAnimationStarted")) {
            stride_along(w, bot, pawn, w.get_vec(pawn, "DirectionOfMovement"), integer(w, pawn, "DeltaRotation"), dt);
            return;
        }
    } else if (state == 42 || state == 43) {
        // 0120B3B0. The turn ends toward the place he goes to now.
        clock = "TimeIntoAnimation";
        length = "AnimationLength";
        Vec3 to{};
        w.event_parms(bot, "GetMoveToDestination", {}, [&](Function* fn, const uint8_t* args) {
            std::memcpy(&to, args + fn->return_prop->offset, sizeof to);
        });
        const auto at = w.get_vec(pawn, "Location");
        auto wanted = w.get_rot(move, "WantedRotation");
        const int yaw = MeBotTurn::yaw_of({to.x - at.x, to.y - at.y, 0});
        if (std::abs(MeBotTurn::wrap(wanted.yaw - yaw)) < 2000) {
            wanted.yaw = yaw;
            w.set_rot(move, "WantedRotation", wanted);
            const int body = integer(w, move, "DeltaPawnRotationYaw");
            set_int(w, move, "DeltaPawnRotationYaw",
                    turn_left_to_do(yaw - integer(w, move, "InitialPawnRotationYaw"), body));
            int legs = turn_left_to_do(yaw - integer(w, move, "InitialLegRotationYaw"),
                                       integer(w, move, "DeltaLegRotationYaw"));
            if (!w.get_bool(pawn, "bGoingForward")) legs += legs >= 0 ? -32768 : 32768;
            set_int(w, move, "DeltaLegRotationYaw", legs);
            const int track = MeBotTurn::wrap(integer(w, move, "AnimationTurnAngle") + yaw);
            w.event_parms(pawn, "UpdateLegToWorldMatrix", [&](Function* fn, uint8_t* args) {
                for (auto* p : fn->own_props)
                    if ((p->prop_flags & CPF_Parm) && p->pk == PropKind::Int)
                        std::memcpy(args + p->offset, &track, sizeof track);
            });
        }
    } else {
        return;
    }
    const float elapsed = w.get_float(move, clock) + dt, duration = w.get_float(move, length);
    w.set_float(move, clock, elapsed);
    if (!(duration > 0.f)) return;
    const float t = elapsed / duration;
    if (w.get_bool(move, "bUseLegRotation"))
        set_int(w, pawn, "LegRotation", ue_trunc(t * integer(w, move, "DeltaLegRotationYaw") +
                                                 integer(w, move, "InitialLegRotationYaw")));
    if (w.get_bool(move, "bUsePawnRotation")) {
        auto turned = w.get_rot(pawn, "Rotation");
        turned.yaw = ue_trunc(t * integer(w, move, "DeltaPawnRotationYaw") +
                              integer(w, move, "InitialPawnRotationYaw"));
        w.set_rot(pawn, "Rotation", turned);
    }
}

bool me_bot_reached_destination(World& w, Object* pawn, Object* goal) {
    if (!w.is_live(goal)) return false;
    const auto actors = apt::property(pawn, "Touching");
    for (int i = 0; i < actors.array().num; ++i)
        if (actors.element(i).object() == goal) return true;
    // 00EAE79A skips the MustTouch gate on non-colliding path nodes.
    if (w.get_bool(goal, "bCollideActors") && w.get_bool(pawn, "bCollideActors") &&
        w.get_bool(goal, "bMustTouchToReach")) return false;
    const auto point = w.get_vec(goal, "Location");
    if (!reached(w, pawn, point, goal)) return false;
    if (apt::is_a(goal, "NavigationPoint")) me_set_bot_anchor(w, pawn, goal);
    return true;
}

// ATdBotPawn::vf_410 (0x01233c10), after the velocity of every pawn: a runner comes to the edge with the speed of his jump.
Vec3 me_runner_velocity(World& w, Object* pawn, Vec3 v, float now, float gravity) {
    const auto edge = takeoff(w, w.get_object(pawn, "myController"), pawn, gravity);
    const bool started = w.get_bool(pawn, "bIsAccelerating");
    if (!edge) {
        if (started) w.set_bool(pawn, "bIsAccelerating", false);
        return v;
    }
    const auto kept = apt::property(pawn, "InterpolationInformation");
    const auto field = [&](const char* name) -> float& {
        const auto at = kept.field(name);
        if (!at.data || at.property->pk != PropKind::Float) throw std::runtime_error("TdBotPawn.InterpolationInformation has another shape");
        return *reinterpret_cast<float*>(const_cast<uint8_t*>(at.data));
    };
    if (!started) {
        w.set_bool(pawn, "bIsAccelerating", true);
        const Vec3 at = w.get_vec(pawn, "Location");
        const long double x = (long double)edge->at.x - at.x, y = (long double)edge->at.y - at.y;
        const float speed = w.get_float(pawn, "VelocityMagnitude2D");
        const float seconds = float(std::sqrt(y*y + x*x) / (((long double)speed + edge->speed)*.5f));
        field("StartTime") = now;
        field("EndTime") = float((long double)now + seconds);
        field("StartValue") = speed;
        field("EndValue") = edge->speed;
        field("Value") = speed;
    }
    const float goal = field("EndValue");
    const float step = ease(now, field("StartTime"), field("EndTime"), field("StartValue"), goal);
    if (std::fabs((long double)goal - step) < std::fabs((long double)goal - field("Value"))) field("Value") = step;
    const float speed = field("Value");
    const Vec3 way = me_safe_normal(v);
    return {way.x*speed, way.y*speed, way.z*speed};
}

void me_start_move_toward(Vm& vm, Object* controller, Object* pawn, Object* goal,
                          Object* focus, float offset, bool strafe) {
    start_move<true>(vm, controller, pawn, goal, vm.world->get_vec(goal, "Location"), focus, offset, strafe);
}

void register_me_path_natives(Vm& vm) {
    const struct { const char* path; NativeFn fn; } entries[] = {
        {"Engine.Controller.ActorReachable", td_actor_reachable},
        {"Engine.Controller.MoveTo", td_move_to},
        {"Engine.Pawn.ReachedPoint", td_reached_point},
        {"Engine.Controller.FindPathTo", td_find_path<false>},
        {"Engine.Controller.FindPathToward", td_find_path<true>},
        {"Engine.NavigationPoint.GetReachSpecTo", td_reach_spec},
        {"Engine.NavigationPoint.Occupy", td_occupy<true>},
        {"Engine.NavigationPoint.Unoccupy", td_occupy<false>},
        {"Engine.NavigationPoint.Usage", td_usage},
        {"TdGame.TdAIController.UpdateCurrentRouteDist", td_update_distance},
        {"TdGame.TdAIController.EnoughSpaceForStartMove", td_enough_space},
        {"TdGame.TdAIController.IsForcedToWalkToNextNode", td_forced_walk},
        {"TdGame.TdAIController.TdMoveTo", td_controller_move_to},
    };
    for (auto& entry : entries)
        if (!vm.register_native(entry.path, entry.fn))
            throw std::runtime_error(std::string("missing PC declaration: ") + entry.path);
}
}  // namespace amr
