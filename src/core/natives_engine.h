// Engine natives the level actors call: transforms, collision flags, owner and
// base bookkeeping, and the actor iterators. Registered by function path, so
// the native indices and parameter lists come from the game's own packages.
#pragma once

#include <cstdint>
#include <functional>

namespace amr {
struct Object;
void activate_particle_component(Object* component, Object* particle);

class World;
// The C++ AActor::setPhysics body behind Engine.Actor.SetPhysics: writes the
// mode and notifies the physics volume. Returns false when nothing changed.
bool actor_set_physics(World& world, Object* actor, uint8_t physics);

// The KillParticlesForced walk: visits the component's non-null
// EmitterInstances slots in ascending order with (slot, instance, argument),
// where argument is the force-kill call's 0.
void for_each_emitter_instance_slot(
    Object* component, const std::function<void(int32_t, uint32_t, int32_t)>& kill);

class Vm;
class World;

void tick_camera_anims(World& world, Object* camera, float dt);

// Registers the Engine.Actor, Engine.WorldInfo, Engine.DecalComponent and
// Engine.InterpActor natives implemented in natives_engine.cpp. `world` is
// used for actor enumeration, property access and events; Vm::world is set by
// World's constructor, so the two must be the same object.
void register_engine_actor_natives(Vm& vm, World& world);

}  // namespace amr
