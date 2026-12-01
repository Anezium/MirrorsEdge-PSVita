// Kynapse controller natives (natives_kynapse.h). Behaviour comes from
// exchange/specs/SPEC-kynapse.md and SPEC-W1-spawn-lifecycle.md: retail
// ActivateKynapseBrain, SetBrainState (forwarding to 0x822717A0) and
// GetBrainState check the controller's associated actor (+0x22C) and cached
// middleware entity (+0x3F0), the entity's brain (+0x18) and the brain type;
// the state is brain +0x140 and the activation flag brain +0xC8. Here the
// associated actor is Controller.Pawn and the cached entity is the table
// below, keyed by controller (docs/KNOWN_DIVERGENCES.md).
#include "natives_kynapse.h"

#include <cstring>
#include <set>
#include <string>
#include <unordered_map>

#include "linker.h"
#include "names.h"
#include "objects.h"
#include "vm.h"
#include "world.h"
#ifdef AMR_HOST_NAVIGATION
#include "core/sphinx/world_service.h"
#endif

namespace amr {
namespace {

std::unordered_map<Object*, KynapseEntity>& entities() {
    static std::unordered_map<Object*, KynapseEntity> table;
    return table;
}

void log_once(Vm& vm, const char* native, const char* what) {
    static std::set<std::string> seen;
    if (!seen.insert(native).second) return;
    vm.log().push_back(std::string(native) + ": " + what);
}

// An object, component or class reference by property name (null otherwise).
Object* ref_of(World& world, Object* o, const char* name) {
    Property* p = world.prop_of(o, name);
    if (!p || !o->props ||
        (p->pk != PropKind::Object && p->pk != PropKind::Component && p->pk != PropKind::Class))
        return nullptr;
    Object* v = nullptr;
    std::memcpy(&v, o->props + p->offset, sizeof v);
    return v;
}

World* world_of(Vm& vm, Frame& f) {
    if (!vm.world) vm.fail(&f, "Kynapse native called without a World");
    return vm.world;
}

void n_GetBrainState(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    KynapseBrain* brain = kynapse_controller_brain(*world_of(vm, f), self);
    if (!brain)
        log_once(vm, "Kynapse.KynapseAIController.GetBrainState",
                 "no Kynapse entity or brain is associated; returns -1 "
                 "as the retail missing-association path does");
    if (r) put_int(r, brain ? brain->state : -1);
}

void n_SetBrainState(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const int32_t value = vm.get_int(f);
    vm.finish(f);
    KynapseBrain* brain = kynapse_controller_brain(*world_of(vm, f), self);
    if (brain) {
        brain->state = value;  // copied as is, no range check
        return;
    }
    log_once(vm, "Kynapse.KynapseAIController.SetBrainState",
             "no Kynapse entity or brain is associated; the state is not stored, as on the "
             "retail missing-association path");
}

void n_ActivateKynapseBrain(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const bool activate = vm.get_bool(f);
    vm.finish(f);
    KynapseBrain* brain = kynapse_controller_brain(*world_of(vm, f), self);
    if (brain) {
        brain->active = activate;
        return;
    }
    log_once(vm, "Kynapse.KynapseAIController.ActivateKynapseBrain",
             "no Kynapse entity or brain is associated; nothing is activated, as on the "
             "retail missing-association path");
}

#ifdef AMR_HOST_NAVIGATION
void n_ConfigSphinxAgent(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* action = vm.get_object(f);
    vm.finish(f);
    World& world = *world_of(vm, f);
    if (auto* service = world.sphinx_service(); service && kynapse_controller_brain(world, self))
        service->configure(world.get_object(self, "Pawn"), action);
}

void n_KynapseTakeDamager(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* instigator = vm.get_object(f);
    Vec3 hit{}, momentum{};
    vm.get_struct(f, &hit, sizeof hit);
    const int32_t damage = vm.get_int(f);
    Object* damage_class = vm.get_object(f);
    vm.get_struct(f, &momentum, sizeof momentum);
    vm.finish(f);
    World& world = *world_of(vm, f);
    if (auto* service = world.sphinx_service(); service && kynapse_controller_brain(world, self))
        service->queue_damage(world.get_object(self, "Pawn"), instigator, damage, hit, momentum, damage_class);
}

void n_SphinxAnimEnd(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* node = vm.get_object(f);
    (void)vm.get_float(f);
    (void)vm.get_float(f);
    vm.finish(f);
    if (auto* service = world_of(vm, f)->sphinx_service()) service->animation_ended(self, node);
}

void n_InitKynapseEntity(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    if (auto* service = world_of(vm, f)->sphinx_service()) service->init_handle(self);
}

void n_AddKynapseEntity(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    if (auto* service = world_of(vm, f)->sphinx_service()) service->add_handle(self);
}
#endif

// Latent commands: SPEC-kynapse.md describes the start of each action (state
// frame LatentAction 2000..2006 and the controller's saved target), but the
// poll handlers and the brain query below them are open. They are not
// implemented: the arguments are consumed, the call returns false and nothing
// is written.
void n_KynapseGoTo(Vm& vm, Frame& f, Object*, uint8_t* r) {
    float dest[3] = {0, 0, 0};
    vm.get_struct(f, dest, sizeof dest);
    vm.finish(f);
    log_once(vm, "Kynapse.KynapseAIController.KynapseGoTo",
             "latent Kynapse movement is not implemented; returns false and starts no action");
    if (r) put_bool(r, false);
}

void duration_command(Vm& vm, Frame& f, uint8_t* r, const char* path) {
    (void)vm.get_float(f);
    vm.finish(f);
    log_once(vm, path, "latent Kynapse command is not implemented; returns false and starts no "
                       "action");
    if (r) put_bool(r, false);
}

void target_command(Vm& vm, Frame& f, uint8_t* r, const char* path) {
    (void)vm.get_object(f);
    (void)vm.get_float(f);
    vm.finish(f);
    log_once(vm, path, "latent Kynapse command is not implemented; returns false and starts no "
                       "action");
    if (r) put_bool(r, false);
}

void n_KynapseWander(Vm& vm, Frame& f, Object*, uint8_t* r) {
    duration_command(vm, f, r, "Kynapse.KynapseAIController.KynapseWander");
}
void n_KynapseFlee(Vm& vm, Frame& f, Object*, uint8_t* r) {
    duration_command(vm, f, r, "Kynapse.KynapseAIController.KynapseFlee");
}
void n_KynapseHide(Vm& vm, Frame& f, Object*, uint8_t* r) {
    duration_command(vm, f, r, "Kynapse.KynapseAIController.KynapseHide");
}
void n_KynapseShoot(Vm& vm, Frame& f, Object*, uint8_t* r) {
    target_command(vm, f, r, "Kynapse.KynapseAIController.KynapseShoot");
}
void n_KynapseFollow(Vm& vm, Frame& f, Object*, uint8_t* r) {
    target_command(vm, f, r, "Kynapse.KynapseAIController.KynapseFollow");
}

// AliceGame.AliceGameKynapsePawn.CustomNPC() (retail anchor 0x82AABCB0, no
// behaviour spec). The cooked PostBeginPlay calls it first, before the NPC
// attachment components and the parent PostBeginPlay. Its body is native
// only; what it customises is not known, so nothing is applied.
void n_CustomNPC(Vm& vm, Frame& f, Object*, uint8_t*) {
    vm.finish(f);
    log_once(vm, "AliceGame.AliceGameKynapsePawn.CustomNPC",
             "the NPC customisation native has no behaviour spec; nothing is customised and "
             "PostBeginPlay continues");
}

}  // namespace

void kynapse_cache_entity(Object* controller, const KynapseEntity& entity) {
    if (controller) entities()[controller] = entity;
}

void kynapse_clear_entity(Object* controller) { entities().erase(controller); }

void kynapse_remove_objects(const std::unordered_set<Object*>& removed) {
    auto& table = entities();
    for (auto it = table.begin(); it != table.end(); ) {
        if (removed.count(it->first) || removed.count(it->second.pawn)) it = table.erase(it);
        else ++it;
    }
}

void kynapse_reset_entities() { entities().clear(); }

KynapseEntity* kynapse_entity(Object* controller) {
    auto it = entities().find(controller);
    return it == entities().end() ? nullptr : &it->second;
}

KynapseBrain* kynapse_controller_brain(World& world, Object* controller) {
    if (!controller || !controller->props) return nullptr;
    Object* pawn = ref_of(world, controller, "Pawn");
    if (!pawn) return nullptr;
    KynapseEntity* entity = kynapse_entity(controller);
    if (!entity || !entity->has_brain || !entity->brain.compatible || (entity->pawn && entity->pawn != pawn)) return nullptr;
    return &entity->brain;
}

void register_kynapse_natives(Vm& vm, World& world) {
    if (vm.world != &world) vm.log().push_back("Kynapse natives bound to a different World than the Vm");
    struct Entry {
        const char* path;
        NativeFn fn;
    };
    static const Entry table[] = {
#ifdef AMR_HOST_NAVIGATION
        {"AliceGame.AliceGameKynapseAIController.ConfigSphinxAgent", n_ConfigSphinxAgent},
        {"AliceGame.AliceGameKynapseAIController.KynapseTakeDamager", n_KynapseTakeDamager},
        {"AliceGame.AliceGameKynapsePawn.SphinxAnimEnd", n_SphinxAnimEnd},
        {"Kynapse.KynapseHandle.InitKynapseEntity", n_InitKynapseEntity},
        {"Kynapse.KynapseHandle.AddKynapseEntity", n_AddKynapseEntity},
#endif
        {"Kynapse.KynapseAIController.GetBrainState", n_GetBrainState},
        {"Kynapse.KynapseAIController.SetBrainState", n_SetBrainState},
        {"Kynapse.KynapseAIController.ActivateKynapseBrain", n_ActivateKynapseBrain},
        {"Kynapse.KynapseAIController.KynapseGoTo", n_KynapseGoTo},
        {"Kynapse.KynapseAIController.KynapseWander", n_KynapseWander},
        {"Kynapse.KynapseAIController.KynapseFlee", n_KynapseFlee},
        {"Kynapse.KynapseAIController.KynapseHide", n_KynapseHide},
        {"Kynapse.KynapseAIController.KynapseShoot", n_KynapseShoot},
        {"Kynapse.KynapseAIController.KynapseFollow", n_KynapseFollow},
        {"AliceGame.AliceGameKynapsePawn.CustomNPC", n_CustomNPC},
    };
    for (const Entry& e : table)
        if (!vm.register_native(e.path, e.fn))
            vm.log().push_back(std::string("Kynapse native not found: ") + e.path);
}

}  // namespace amr
