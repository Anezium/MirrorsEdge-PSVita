#pragma once

namespace amr {
class Vm;
class World;
struct Object;

void register_me_ai_natives(Vm& vm);
void me_check_bot_fire(World& world, Object* controller);
void me_tick_bot_sight(World& world, Object* controller);
void me_tick_pilot_sight(World& world, Object* controller);
}  // namespace amr
