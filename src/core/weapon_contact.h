#pragma once

namespace amr {
struct Object;
class Vm;
class World;

// Returns true for the native melee notify class, which has no cooked Notify
// body to dispatch at the ordinary AnimNotify script entry point.
bool weapon_melee_notify(World& world, Object* pawn, Object* notify);
void weapon_melee_tick(World& world, Object* weapon, float dt = 0.f);
void register_weapon_melee_natives(Vm& vm);
}  // namespace amr
