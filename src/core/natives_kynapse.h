// Kynapse controller natives and the entity association used by the host world service.
#pragma once

#include <cstdint>
#include <unordered_set>

namespace amr {

class Vm;
class World;
struct Object;

// The middleware brain the retail accessors reach. `compatible` stands for the
// retail brain type-hierarchy check (type descriptor 0x8336C944).
struct KynapseBrain {
    bool compatible = true;
    int32_t state = 0;
    bool active = false;
};

// The middleware entity a KynapseAIController caches (+0x3F0 on Xbox 360).
// In retail the KynapseHandle creation callback copies it into the pawn's
// controller; its brain is entity +0x18 (SPEC-W1-spawn-lifecycle.md).
struct KynapseEntity {
    bool has_brain = false;
    KynapseBrain brain;
    Object* pawn = nullptr;
};

// Caches or clears the entity of a controller. The pointer returned by
// kynapse_entity stays valid until the controller's entity is cleared.
void kynapse_cache_entity(Object* controller, const KynapseEntity& entity);
void kynapse_clear_entity(Object* controller);
void kynapse_remove_objects(const std::unordered_set<Object*>& removed);
void kynapse_reset_entities();
KynapseEntity* kynapse_entity(Object* controller);

// The brain the accessors select for `controller`: the associated actor
// (Controller.Pawn) must be set, the controller must cache an entity, the
// entity must have a brain and the brain must pass the type check. Null
// otherwise (the retail missing-association path).
KynapseBrain* kynapse_controller_brain(World& world, Object* controller);

// Registers Kynapse.KynapseAIController.GetBrainState, SetBrainState,
// ActivateKynapseBrain and the latent commands (GoTo, Wander, Flee, Hide,
// Shoot, Follow). The latent commands consume their arguments, log once that
// they are not implemented and return false. Also registers
// AliceGame.AliceGameKynapsePawn.CustomNPC, which has no spec and changes
// nothing (logged once).
void register_kynapse_natives(Vm& vm, World& world);

}  // namespace amr
