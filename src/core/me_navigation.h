#pragma once

#include <cstdint>
#include <unordered_set>
#include <vector>

namespace amr {
// Boot experiment. Keep the unbound search and independent mover sweeps.
inline bool me_path_slow = false;
extern bool travel_slow;
// Boot experiment. Test every field of a search on each access, look at every
// mover on each of its rays and cast the ray of a way again.
extern bool search_slow;
class World;
class Vm;
class ObjectSet;
struct Object;
struct Vec3;
struct RouteRays;

// Test hook: the paths that lead to another level's node, and how often their fields were searched by name.
struct CrossingCount { uint64_t paths = 0, searches = 0; };
extern CrossingCount me_crossings;

// ULevel navigation lists share the nextNavigationPoint field with the
// active world. Only splice at load boundaries, while the level is live.
void me_link_navigation(World& w, Object* level, const std::vector<Object*>& actors);
void me_unlink_navigation(World& w, const ObjectSet& removed);

void me_set_bot_anchor(World& w, Object* pawn, Object* node);
void me_find_bot_anchor(World& w, Object* controller);
Object* me_nearby_node(World& w, Object* pawn, Vec3 point, bool start, float* away = nullptr,
                       RouteRays* rays = nullptr);
// AController::LineOfSightTo from the eyes of his pawn.
bool me_controller_sees(World& w, Object* bot, Object* other);
// ANavigationPoint::IsUsableAnchorFor and its overrides.
bool me_usable_anchor(World& w, Object* pawn, Object* node);
Object* me_node_on_link(World& w, Object* pawn, const std::vector<Object*>& route);
bool me_bot_clear_way(World& w, Object* pawn, Vec3 to, RouteRays* rays = nullptr);
bool me_inside_path_limits(World& w, Object* limits, Vec3 pos);
void register_me_path_natives(Vm& vm);
void me_start_move_toward(Vm& vm, Object* controller, Object* pawn, Object* goal,
                          Object* focus, float offset, bool strafe);
// One tick of a start (42, 43) or a stop (41), before the physics.
void me_tick_bot_gait(World& w, Object* pawn, Object* move, float dt);
// After his velocity of the tick: the speed for the leap ahead of him.
void me_force_bot_speed(World& w, Object* pawn);
bool me_bot_reached_destination(World& w, Object* pawn, Object* actor);
bool me_colleague_stands_at(World& w, Object* controller, Vec3 point);
bool me_bot_point_reachable(World& w, Object* controller, Vec3 destination);
}  // namespace amr
