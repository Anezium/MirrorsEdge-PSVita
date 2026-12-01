// Engine natives the level actors call: transforms, collision flags, owner and
// base bookkeeping, and the actor iterators. Registered by function path, so
// the native indices and parameter lists come from the game's own packages.
#pragma once

#include "objects.h"

namespace amr {
struct Object;
void activate_particle_component(Object* component, Object* particle);
class World;
// Routes through the world's ParticleLife when it owns the component.
void activate_particle_component(World& world, Object* component, Object* particle);

// The flag writes the particle natives make without the lifecycle
// (particle_life 0), kept as the comparison path and for components that
// belong to class defaults or archetypes.
void particle_legacy_activate(Object* component, bool just_attached);
void particle_legacy_deactivate(Object* component);
void particle_legacy_set_template(Object* component, Object* system);

class Vm;
class World;
NativeFn alice_camera_project_native();

// Registers the Engine.Actor, Engine.WorldInfo, Engine.DecalComponent and
// Engine.InterpActor natives implemented in natives_engine.cpp. `world` is
// used for actor enumeration, property access and events; Vm::world is set by
// World's constructor, so the two must be the same object.
void register_engine_actor_natives(Vm& vm, World& world);

}  // namespace amr
