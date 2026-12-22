#pragma once

namespace amr {
class Vm;
class World;
struct Object;

void register_me_ai_natives(Vm& vm);
void me_check_bot_fire(World& world, Object* controller);
void me_tick_bot_aim(World& world, Object* controller, float dt);
void me_tick_bot_sight(World& world, Object* controller);
// EnemyDistance, EnemyDir and EnemyDot for the training partner, who has no Team.
void me_track_player_without_team(World& world, Object* controller);
void me_update_route_distance(World& world, Object* controller);
}  // namespace amr
