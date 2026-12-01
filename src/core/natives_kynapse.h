// Kynapse controller natives and the entity association used by the host world service.
#pragma once

#include <cstdint>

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
    // The current enemy pawn (retail brain +0x178). The Sphinx world service
    // keeps it equal to its fight target; GetLookatPawn returns it.
    Object* enemy = nullptr;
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
KynapseEntity* kynapse_entity(Object* controller);

// The brain the accessors select for `controller`: the associated actor
// (Controller.Pawn) must be set, the controller must cache an entity, the
// entity must have a brain and the brain must pass the type check. Null
// otherwise (the retail missing-association path).
KynapseBrain* kynapse_controller_brain(World& world, Object* controller);

#ifdef AMR_HOST_NAVIGATION
bool kynapse_damage_notification_allowed(World& world, Object* pawn, int32_t brain_state);
#endif

// Registers Kynapse.KynapseAIController.GetBrainState, SetBrainState,
// ActivateKynapseBrain and the latent commands (GoTo, Wander, Flee, Hide,
// Shoot, Follow). The latent commands consume their arguments, log once that
// they are not implemented and return false. The host also registers
// CustomNPC attachment setup and the Sphinx runtime callbacks.
void register_kynapse_natives(Vm& vm, World& world);

}  // namespace amr
