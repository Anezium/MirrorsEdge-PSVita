// Engine natives the level actors call: transforms, collision flags, owner and
// base bookkeeping, and the actor iterators. Registered by function path, so
// the native indices and parameter lists come from the game's own packages.
#pragma once

namespace amr {
struct Object;
void activate_particle_component(Object* component, Object* particle);

class Vm;
class World;

void tick_camera_anims(World& world, Object* camera, float dt);

// Registers the Engine.Actor, Engine.WorldInfo, Engine.DecalComponent and
// Engine.InterpActor natives implemented in natives_engine.cpp. `world` is
// used for actor enumeration, property access and events; Vm::world is set by
// World's constructor, so the two must be the same object.
void register_engine_actor_natives(Vm& vm, World& world);

}  // namespace amr
