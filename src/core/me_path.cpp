// Navigation for the v536 patrol controllers. A reach spec is directed.
// Keep the script's RouteCache in travel order, separate from the open list.
#include "frame_timers.h"
#include "me_navigation.h"
#include "me_bot_motion.h"

#include "actor_collision.h"
#include "particle_source.h"
#include "ue_math.h"
#include "world.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <queue>
#include <stdexcept>

namespace amr {
namespace {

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
float distance_xy(Vec3 a, Vec3 b) {
    const float x = b.x - a.x, y = b.y - a.y;
    return std::sqrt(x*x + y*y);
}
Vec3 direction(Vec3 a, Vec3 b) {
    float len = distance_xy(a, b);
    return len > .0001f ? Vec3{(b.x-a.x)/len, (b.y-a.y)/len, 0.f} : Vec3{};
}

Object* endpoint(Object* spec) {
    return apt::property(spec, "End").field("Nav").object();
}
Object* reach_spec(Object* from, Object* to) {
    if (!from || !to) return nullptr;
    auto links = apt::property(from, "PathList");
    const int count = links.array().num;
    for (int i = 0; i < count; ++i) {
        auto* spec = links.element(i).object();
        if (endpoint(spec) == to) return spec;
    }
    return nullptr;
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

// Only the property addresses live for the duration of a search. Bind each
// field on first use to preserve name interning order, even on sparse classes.
struct PathFields {
    enum Field {
        Next, Previous, NextOrdered, PrevOrdered, Visited, EndPoint, TransientEnd, Weight,
        Extra, Transient, Fear, Cost, Radius, Height, Landing, Flags, Distance, Turn,
        HeightDiff, Jump, Switch, Count
    };
    struct Row {
        Class* type;
        Property* props[Count]{};
        unsigned bound = 0;
    };
    World& w;
    bool slow;
    std::vector<Row> rows;

    Property* prop(Object* o, Field id, const char* name) {
        if (slow || !o || !o->cls) return w.prop_of(o, name);
        auto it = std::find_if(rows.begin(), rows.end(), [&](const Row& row) { return row.type == o->cls; });
        if (it == rows.end()) {
            rows.push_back({o->cls});
            it = rows.end() - 1;
        }
        if (!(it->bound & (1u << id))) {
            it->props[id] = w.prop_of(o, name);
            it->bound |= 1u << id;
        }
        return it->props[id];
    }
    int number(Object* o, Field id, const char* name) {
        if (slow) return integer(w, o, name);
        auto* p = prop(o, id, name);
        int32_t value = 0;
        if (p && p->pk == PropKind::Int && o->props) std::memcpy(&value, o->props + p->offset, sizeof value);
        return value;
    }
    void store(Object* o, Field id, const char* name, int32_t value) {
        if (slow) return set_int(w, o, name, value);
        auto* p = prop(o, id, name);
        if (p && p->pk == PropKind::Int && o->props) std::memcpy(o->props + p->offset, &value, sizeof value);
    }
    bool flag(Object* o, Field id, const char* name) {
        if (slow) return w.get_bool(o, name);
        auto* p = prop(o, id, name);
        return p && p->pk == PropKind::Bool && o->props && bool_get(p, o->props + p->offset);
    }
    Object* link(Object* o, Field id, const char* name) {
        if (slow) return w.get_object(o, name);
        auto* p = prop(o, id, name);
        Object* value = nullptr;
        if (p && (p->pk == PropKind::Object || p->pk == PropKind::Component) && o->props)
            std::memcpy(&value, o->props + p->offset, sizeof value);
        return value;
    }
    // Only navigation links. Base and CollisionComponent require notifications.
    void set_link(Object* o, Field id, const char* name, Object* value) {
        if (slow) return w.set_object(o, name, value);
        auto* p = prop(o, id, name);
        if (p && (p->pk == PropKind::Object || p->pk == PropKind::Component) && o->props)
            std::memcpy(o->props + p->offset, &value, sizeof value);
    }
};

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
    mutable PathFields fields{w, true, {}};

    Travel(World& world, Object* who, Object* p, Object* start, Object* target, Vec3 finish)
        : w(world), bot(who), pawn(p), anchor(start), goal(target), limits(w.get_object(bot, "PathLimits")),
          origin(w.get_vec(pawn, "Location")), size(actor_shape(w, pawn).half_extent),
          fall_speed(int(w.get_float(pawn, "MaxFallSpeed") * w.get_float(pawn, "AIMaxFallSpeedFactor"))),
          // 01232680 folds the TdBotPawn takedown bit into R_JUMP and
          // R_SPECIAL together. bCanJump alone does not grant those specs.
          capabilities((w.get_bool(pawn, "bCanWalk") ? 1 : 0) |
                       (w.get_bool(pawn, "bCanFly") ? 2 : 0) |
                       (w.get_bool(pawn, "bCanSwim") ? 4 : 0) |
                       (w.get_bool(pawn, "bCanDoTakedownMoves") ? 40 : 0)),
          safer(w.get_bool(bot, "bUseSaferPaths")), old_path(apt::property(bot, "OldPath")) {
        if (limits && (!w.get_bool(limits, "bEnabled") || me_inside_path_limits(w, limits, finish)))
            limits = nullptr;
    }

    int cost(Object* spec, Object* prev, Object* from, Object* to) const {
        if (!spec || !to || !w.is_live(to) || apt::is_a(spec, "ProscribedReachSpec") ||
            fields.number(spec, PathFields::Radius, "CollisionRadius") < int(size.x) || fields.number(spec, PathFields::Height, "CollisionHeight") < int(size.z) ||
            fields.number(spec, PathFields::Landing, "MaxLandingVelocity") > fall_speed ||
            w.get_bool(to, "bBlocked") || (to != goal && apt::is_a(to, "CoverSlotMarker")))
            return kBlocked;
        const int flags = fields.number(spec, PathFields::Flags, "reachFlags");
        if (flags & ~capabilities) return kBlocked;
        const auto end = w.get_vec(to, "Location");
        if (limits && !me_inside_path_limits(w, limits, end)) return kBlocked;
        if (!safer) {
            for (int i = 0, n = old_path.array().num; i < n; ++i)
                if (old_path.element(i).object() == spec) return 1;
        }
        int64_t total = int64_t(fields.number(spec, PathFields::Distance, "Distance")) + fields.number(to, PathFields::Cost, "Cost");
        if (apt::is_a(to, "TdMoveNode")) total += integer(w, to, "SpecialMoveCost");
        const auto at = w.get_vec(from, "Location");
        const auto dir = direction(at, end);
        if (prev) {
            const auto prior = direction(w.get_vec(prev, "Location"), at);
            const float dot = std::clamp(dir.x*prior.x + dir.y*prior.y, 0.f, 1.f);
            total += int(fields.number(spec, PathFields::Turn, "CostFor90DegTurn") * (1.f - dot*dot));
        }
        if (end.z - origin.z > 200.f) total += fields.number(spec, PathFields::HeightDiff, "CostForHeightDiff");
        if (flags & 8) total += fields.number(spec, PathFields::Jump, "CostForJumpSpecs");
        if (!safer && from == anchor && w.get_float(bot, "EnemyDistance") > 800.f) {
            const auto v = w.get_vec(pawn, "Velocity");
            const float walk = w.get_float(pawn, "AnimationWalkSpeed") + 5.f;
            if (v.x*v.x + v.y*v.y > walk*walk) {
                float front[3];
                rot_to_vector(0, w.get_rot(pawn, "Rotation").yaw, front);
                if (dir.x*front[0] + dir.y*front[1] < .8f)
                    total += fields.number(spec, PathFields::Switch, "CostForDirectionSwitch");
            }
        }
        if (!safer && w.get_bool(bot, "bAvoidPopulatedPaths") && w.get_object(bot, "Enemy")) {
            const auto peers = apt::property(from, "Users");
            const float margin = w.get_float(bot, "EnemyDistance2d") < 800.f ? 50.f : 400.f;
            const float threshold = w.get_float(bot, "EnemyDistance") + margin;
            int others = 0;
            for (int i = 0, n = peers.array().num; i < n; ++i) {
                auto* peer = peers.element(i).object();
                if (peer && peer != bot && w.get_float(peer, "EnemyDistance2d") <= threshold)
                    ++others;
            }
            if (others) {
                float penalty = w.get_float(bot, "PopulatedPathsCost");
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
        return travel.cost(spec, nullptr, start, target) < kBlocked;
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
            ok = reachable(w, bot, pawn, target);
            if (!ok) {
                w.set_object(bot, "LastFailedReach", target);
                w.set_float(bot, "FailedReachTime", t);
                w.set_vec(bot, "FailedReachLocation", from);
            }
        }
    }
    if (result) put_bool(result, ok);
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
    auto* start = w.get_object(pawn, "Anchor");
    if (!start || !w.is_live(start)) {
        me_find_bot_anchor(w, bot);
        start = w.get_object(pawn, "Anchor");
    }
    if (!start) return nullptr;
    auto* end = apt::is_a(actor, "NavigationPoint") ? actor : w.get_object(actor, "Anchor");
    if (!end || !w.is_live(end)) end = me_nearby_node(w, pawn, finish, false);
    if (!end) return nullptr;
    if (end == start && !actor) {
        const auto v = w.get_vec(pawn, "Velocity");
        if (v.x*v.x + v.y*v.y <= 350.f * 350.f) {
            const auto origin = w.get_vec(start, "Location");
            const auto a = direction(origin, finish);
            const auto b = direction(origin, w.get_vec(pawn, "Location"));
            if (reached(w, pawn, finish, nullptr) || a.x*b.x + a.y*b.y > .9f) return nullptr;
        }
    }
    const int mask = integer(w, bot, "PathNetworkMask");
    const int a = integer(w, start, "NetworkID"), b = integer(w, end, "NetworkID");
    if ((a & mask) != (b & mask) && a != -1 && b != -1) return nullptr;
    if (max_length <= 0 || max_length > kBlocked) max_length = kBlocked;
    const Travel travel(w, bot, pawn, start, actor, finish);
    auto search = [&](bool slow, auto remember) -> Object* {
        auto& fields = travel.fields;
        fields.slow = slow;
        bool have_start = false, have_end = false;
        for (auto* p = w.get_object(w.world_info(), "NavigationPointList"); p;
             p = fields.link(p, PathFields::Next, "nextNavigationPoint")) {
            remember(p);
            have_start |= p == start;
            have_end |= p == end;
            fields.set_link(p, PathFields::Previous, "previousPath", nullptr);
            fields.set_link(p, PathFields::NextOrdered, "nextOrdered", nullptr);
            fields.set_link(p, PathFields::PrevOrdered, "prevOrdered", nullptr);
            w.set_bool(p, "bAlreadyVisited", false);
            w.set_bool(p, "bEndPoint", p == end || fields.flag(p, PathFields::TransientEnd, "bTransientEndPoint"));
            w.set_bool(p, "bTransientEndPoint", false);
            fields.store(p, PathFields::Weight, "visitedWeight", kBlocked);
            const auto cost = int64_t(fields.number(p, PathFields::Extra, "ExtraCost")) + fields.number(p, PathFields::Transient, "TransientCost") +
                              fields.number(p, PathFields::Fear, "FearCost");
            fields.store(p, PathFields::Cost, "Cost", int(std::clamp<int64_t>(cost, -kBlocked, kBlocked)));
            fields.store(p, PathFields::Transient, "TransientCost", 0);
        }
        if (!have_start || !have_end) return nullptr;
        std::priority_queue<Pending> open;
        int ordinal = 0;
        fields.store(start, PathFields::Weight, "visitedWeight", 0);
        open.push({0, ordinal++, start});
        Object* best = nullptr;
        float closest = distance(w.get_vec(start, "Location"), finish);
        while (!open.empty()) {
            const auto next = open.top();
            open.pop();
            auto* from = next.node;
            if (fields.flag(from, PathFields::Visited, "bAlreadyVisited")) continue;
            remember(from);
            w.set_bool(from, "bAlreadyVisited", true);
            if (fields.flag(from, PathFields::EndPoint, "bEndPoint")) {
                best = from;
                break;
            }
            if (partial) {
                const auto d = distance(w.get_vec(from, "Location"), finish);
                if (d < closest) {
                    closest = d;
                    best = from;
                }
            }
            auto* prev = fields.link(from, PathFields::Previous, "previousPath");
            const auto links = apt::property(from, "PathList");
            for (int i = 0, n = links.array().num; i < n; ++i) {
                auto* spec = links.element(i).object();
                auto* to = endpoint(spec);
                if (!to || fields.flag(to, PathFields::Visited, "bAlreadyVisited")) continue;
                const int weight = next.weight + travel.cost(spec, prev, from, to);
                if (weight > max_length || weight >= fields.number(to, PathFields::Weight, "visitedWeight")) continue;
                remember(to);
                fields.store(to, PathFields::Weight, "visitedWeight", weight);
                fields.set_link(to, PathFields::Previous, "previousPath", from);
                open.push({weight, ordinal++, to});
            }
        }
        return best;
    };
    Object* best = nullptr;
#ifndef __vita__
    static const bool check = std::getenv("ME_CHECK_PATH");
    if (check && !me_path_slow) {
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
    auto* first = w.get_object(start, "nextOrdered");
    if (!first || (w.get_byte(pawn, "CurrentWalkingState") != 0 &&
                   w.get_bool(first, "bNeedsVelocityToTrigger"))) {
        first = start;
        ++count;
    }
    array_resize(cache, count, sizeof(Object*));
    auto** points = static_cast<Object**>(cache.data);
    auto* node = first;
    for (int i = 0; i < count; ++i) {
        points[i] = node;
        node = w.get_object(node, "nextOrdered");
    }
    w.set_object(bot, "RouteGoal", best);
    w.set_float(bot, "RouteDist", float(integer(w, best, "visitedWeight")) +
                                  distance(w.get_vec(best, "Location"), finish));
    if (count > 1)
        w.set_float(pawn, "NextPathRadius", float(integer(w, reach_spec(points[0], points[1]), "CollisionRadius")));
    return first;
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
    auto* move = toward && !target ? nullptr : find_path(*vm.world, bot, target, goal, length, partial);
    if (result) put_object(result, move);
}

void td_update_distance(Vm& vm, Frame& f, Object* bot, uint8_t*) {
    vm.finish(f);
    auto& w = *vm.world;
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
    const MeBotStride stride{
        w.get_float(pawn, "AnimationWalkSpeed"), w.get_float(pawn, "AnimationRunSpeed"),
        w.get_float(pawn, "StandToWalk"), w.get_float(pawn, "WalkToRun"), w.get_float(pawn, "RunToWalk"),
        w.get_bool(pawn, "bIsWalking"), w.get_bool(pawn, "bIsSlowWalking"), w.get_bool(bot, "bUseMomentum")
    };
    w.set_vec(pawn, "Acceleration", stride.acceleration(forward, w.get_vec(pawn, "Velocity"), delta, dt));
}

// 01238A21, 011E7FD0. The first leg starts at the saved position. Special
// reaches, precise adjustments and moving targets have their own steering.
Vec3 path_aim(World& w, Object* bot, Object* pawn, Vec3 at, Vec3 point, Object* goal) {
    if (!goal || !apt::is_a(goal, "PathNode") || w.get_byte(pawn, "MovementState") != 1 ||
        w.get_bool(pawn, "bRunPastNode") || w.get_bool(bot, "bWaitForRotation") ||
        w.get_bool(bot, "bIsWalkingToNode")) return point;
    const auto& route = object_array(w, bot, "RouteCache");
    auto* head = route.num ? static_cast<Object**>(route.data)[0] : nullptr;
    if (head && (head != goal || w.get_bool(head, "bNeedsVelocityToTrigger"))) return point;
    auto* anchor = w.get_object(pawn, "Anchor");
    if (!anchor && !w.get_bool(bot, "bFirstMoveTowards")) return point;
    const Vec3 from = !anchor || w.get_bool(bot, "bFirstDestination")
                          ? w.get_vec(bot, "StartingLocation") : w.get_vec(anchor, "Location");
    auto* path = w.get_object(bot, "CurrentPath");
    return me_bot_path_aim(at, from, point, path ? integer(w, path, "CollisionRadius") : 0,
                           integer(w, pawn, "MaxLookAhead"), w.get_float(pawn, "VelocityMagnitude2D"),
                           w.get_float(pawn, "AnimationRunSpeed"));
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
    if (w.get_bool(bot, "bClearFirstMoveTowards")) {
        w.set_bool(bot, "bFirstMoveTowards", false);
        w.set_bool(bot, "bClearFirstMoveTowards", false);
    } else if (w.get_bool(bot, "bFirstMoveTowards")) {
        w.set_bool(bot, "bClearFirstMoveTowards", true);
    }
    const auto at = w.get_vec(pawn, "Location");
    const bool adjusting = w.get_bool(bot, "bAdjusting");
    if (!w.get_bool(pawn, "bRunPastNode") && w.get_byte(pawn, "MovementState") == 1 &&
        (goal ? me_bot_reached_destination(w, pawn, goal) : reached(w, pawn, point, nullptr))) {
        w.set_vec(pawn, "Acceleration", {});
        if (!adjusting && goal) advance_route(w, bot, pawn);
        return true;
    }
    if (!adjusting && goal && apt::is_a(goal, "Pawn")) {
        const float threshold = actor_shape(w, pawn).half_extent.x + actor_shape(w, goal).half_extent.x +
                                .8f * w.get_float(pawn, "MeleeRange");
        if (distance(at, point) < threshold) return true;
    }
    if (w.get_byte(pawn, "Physics") == 1) {
        const auto aim = adjusting ? point : path_aim(w, bot, pawn, at, point, goal);
        steer(w, bot, pawn, direction(at, aim), dt);
    }
    return false;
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

}  // namespace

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
    };
    for (auto& entry : entries)
        if (!vm.register_native(entry.path, entry.fn))
            throw std::runtime_error(std::string("missing PC declaration: ") + entry.path);
}
}  // namespace amr
