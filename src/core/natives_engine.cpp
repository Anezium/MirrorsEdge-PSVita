// Engine natives of the first level: actor transforms, collision flags,
// ownership, bases, the actor iterators and the small WorldInfo/component
// queries the level packages call.
//
// Behaviour follows the game's own recompiled bodies (the SUB_ addresses are
// in docs/ENGINE_NATIVES.md). Many of them are thin wrappers over a virtual
// AActor method: the wrapper only reads its parameters and forwards. We keep
// the script-visible part (property writes, events, return values) and log
// once, per native, when a system this runtime does not have (collision,
// physics simulation, render/attached components, level streaming, local
// players) would have done more. Nothing is silently stubbed.
#include "natives_engine.h"

#include <cstring>
#include <set>
#include <string>
#include <vector>

#include "props.h"
#include "vm.h"
#include "world.h"

namespace amr {
namespace {

World& W(Vm& vm, Frame& f) {
    if (!vm.world) vm.fail(&f, "engine native called without a World");
    return *vm.world;
}

// One log line per native for the part that the runtime cannot simulate.
void log_once(Vm& vm, const char* native, const char* what) {
    static std::set<std::string> seen;
    if (!seen.insert(native).second) return;
    vm.log().push_back(std::string(native) + ": " + what);
}

// --- property access -------------------------------------------------------
// World only exposes get/set for Bool, Float, Object, Name, Vector and
// Rotator. The natives here also need byte values (Physics, CollisionType),
// component references (CollisionComponent) and the owner's Children array,
// so those go through World::prop() and the property storage directly.

Object* get_obj_ref(World& w, Object* o, const char* name) {
    Property* p = w.prop(name);
    if (!p || !o || !o->props) return nullptr;
    if (p->pk != PropKind::Object && p->pk != PropKind::Component && p->pk != PropKind::Class)
        return nullptr;
    Object* v = nullptr;
    std::memcpy(&v, o->props + p->offset, sizeof v);
    return v;
}

uint8_t get_byte(World& w, Object* o, const char* name, uint8_t def) {
    Property* p = w.prop(name);
    if (!p || p->pk != PropKind::Byte || !o || !o->props) return def;
    return o->props[p->offset];
}

void set_byte(World& w, Object* o, const char* name, uint8_t v) {
    Property* p = w.prop(name);
    if (!p || p->pk != PropKind::Byte || !o || !o->props) return;
    o->props[p->offset] = v;
}

// A component's properties are not on Engine.Actor, so they are looked up on
// the component object's own class.
Property* class_prop(Object* o, const char* name) {
    return o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
}

void set_float_on(Object* o, const char* name, float v) {
    Property* p = class_prop(o, name);
    if (!p || p->pk != PropKind::Float || !o->props) return;
    std::memcpy(o->props + p->offset, &v, 4);
}

void set_bool_on(Object* o, const char* name, bool v) {
    Property* p = class_prop(o, name);
    if (!p || p->pk != PropKind::Bool || !o->props) return;
    bool_set(p, o->props + p->offset, v);
}

void set_int_on(Object* o, const char* name, int32_t v) {
    Property* p = class_prop(o, name);
    if (!p || p->pk != PropKind::Int || !o->props) return;
    std::memcpy(o->props + p->offset, &v, 4);
}

// AActor::Children, the engine's list of actors owned by this one.
void array_remove(Object* owner, Object* item) {
    Property* ap = owner && owner->cls ? owner->cls->find_prop(names().make("Children")) : nullptr;
    if (!ap || ap->pk != PropKind::Array || !owner->props) return;
    auto* arr = reinterpret_cast<ScriptArray*>(owner->props + ap->offset);
    Property* inner = prop_inner(ap);
    const int32_t es = inner ? inner->elem_size : int32_t(sizeof(Object*));
    if (!inner || es <= 0) return;
    for (int32_t i = 0; i < arr->num; ++i) {
        Object* cur = nullptr;
        std::memcpy(&cur, static_cast<uint8_t*>(arr->data) + i * es, sizeof cur);
        if (cur != item) continue;
        std::memmove(static_cast<uint8_t*>(arr->data) + i * es,
                     static_cast<uint8_t*>(arr->data) + (i + 1) * es,
                     size_t(arr->num - i - 1) * size_t(es));
        array_resize(*arr, arr->num - 1, es);
        return;
    }
}

void array_add(Object* owner, Object* item) {
    Property* ap = owner && owner->cls ? owner->cls->find_prop(names().make("Children")) : nullptr;
    if (!ap || ap->pk != PropKind::Array || !owner->props) return;
    auto* arr = reinterpret_cast<ScriptArray*>(owner->props + ap->offset);
    Property* inner = prop_inner(ap);
    const int32_t es = inner ? inner->elem_size : int32_t(sizeof(Object*));
    if (!inner || es <= 0) return;
    for (int32_t i = 0; i < arr->num; ++i) {
        Object* cur = nullptr;
        std::memcpy(&cur, static_cast<uint8_t*>(arr->data) + i * es, sizeof cur);
        if (cur == item) return;
    }
    array_resize(*arr, arr->num + 1, es);
    std::memcpy(static_cast<uint8_t*>(arr->data) + (arr->num - 1) * es, &item, sizeof item);
}

// First Object/Component/Class parameter, filled from `arg` (an Object**).
void fill_first_object_parm(Function* fn, uint8_t* parms, const void* arg) {
    for (Property* p : fn->own_props) {
        if (!(p->prop_flags & CPF_Parm)) continue;
        if (p->pk != PropKind::Object && p->pk != PropKind::Component && p->pk != PropKind::Class)
            continue;
        std::memcpy(parms + p->offset, arg, sizeof(Object*));
        return;
    }
}

bool same_vec(const Vec3& a, const Vec3& b) {
    return a.x == b.x && a.y == b.y && a.z == b.z;
}
bool same_rot(const Rot3& a, const Rot3& b) {
    return a.pitch == b.pitch && a.yaw == b.yaw && a.roll == b.roll;
}

// --- transforms ------------------------------------------------------------
// AActor::SetLocation / SetLocationNoCheck (SUB_82588838 / SUB_825888D0): read
// the vector, then call the C++ mover, which returns false for a dead actor
// and true when the location is unchanged. There is no collision to block the
// move here, so a live actor always ends up at NewLocation.
void set_location(Vm& vm, Frame& f, Object* self, uint8_t* r, const char* native) {
    Vec3 loc{};
    vm.get_struct(f, &loc, sizeof loc);
    vm.finish(f);
    World& w = W(vm, f);
    if (!self || !w.is_live(self)) {
        if (r) put_bool(r, false);
        return;
    }
    if (same_vec(w.get_vec(self, "Location"), loc)) {
        if (r) put_bool(r, true);
        return;
    }
    w.set_vec(self, "Location", loc);
    log_once(vm, native,
             "collision sweeps, base movement and component transforms are not simulated; "
             "Location is written directly");
    if (r) put_bool(r, true);
}

void n_SetLocation(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    set_location(vm, f, self, r, "Engine.Actor.SetLocation");
}
void n_SetLocationNoCheck(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    set_location(vm, f, self, r, "Engine.Actor.SetLocationNoCheck");
}

// AActor::SetRotation (SUB_82588968 -> SUB_826A6A38): forwards to the C++
// rotation setter, which returns false for a dead actor.
void n_SetRotation(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Rot3 rot{};
    vm.get_struct(f, &rot, sizeof rot);
    vm.finish(f);
    World& w = W(vm, f);
    if (!self || !w.is_live(self)) {
        if (r) put_bool(r, false);
        return;
    }
    if (same_rot(w.get_rot(self, "Rotation"), rot)) {
        if (r) put_bool(r, true);
        return;
    }
    w.set_rot(self, "Rotation", rot);
    log_once(vm, "Engine.Actor.SetRotation",
             "attached actors and component transforms are not rotated; Rotation is written directly");
    if (r) put_bool(r, true);
}

// AActor::SetPhysics (SUB_82672A28): reads the new EPhysics and calls the C++
// setter, which notifies the current physics volume with PhysicsChangedFor.
void n_SetPhysics(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    uint8_t physics = vm.get_byte(f);
    vm.finish(f);
    (void)r;
    World& w = W(vm, f);
    if (!self || !w.is_live(self)) return;
    if (get_byte(w, self, "Physics", 0) == physics) return;
    set_byte(w, self, "Physics", physics);
    if (Object* volume = get_obj_ref(w, self, "PhysicsVolume"))
        w.event(volume, "PhysicsChangedFor", fill_first_object_parm, &self);
    log_once(vm, "Engine.Actor.SetPhysics",
             "physics simulation is not implemented; Physics is written and PhysicsChangedFor is "
             "notified");
}

// AActor::SetHidden (SUB_8258A2F8): bHidden, then mark the components' render
// state dirty.
void n_SetHidden(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    bool hidden = vm.get_bool(f);
    vm.finish(f);
    (void)r;
    World& w = W(vm, f);
    if (!self || !w.is_live(self)) return;
    if (w.get_bool(self, "bHidden") == hidden) return;
    w.set_bool(self, "bHidden", hidden);
    log_once(vm, "Engine.Actor.SetHidden",
             "render components are not simulated; bHidden is written without marking components "
             "dirty");
}

// AActor::SetDrawScale / SetDrawScale3D (SUB_825885F8 / SUB_825886A0): write the
// property and mark components dirty.
void n_SetDrawScale(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    float scale = vm.get_float(f);
    vm.finish(f);
    (void)r;
    World& w = W(vm, f);
    if (!self || !w.is_live(self)) return;
    w.set_float(self, "DrawScale", scale);
    log_once(vm, "Engine.Actor.SetDrawScale",
             "component transforms and bounds are not simulated; DrawScale is written");
}
void n_SetDrawScale3D(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Vec3 scale{};
    vm.get_struct(f, &scale, sizeof scale);
    vm.finish(f);
    (void)r;
    World& w = W(vm, f);
    if (!self || !w.is_live(self)) return;
    w.set_vec(self, "DrawScale3D", scale);
    log_once(vm, "Engine.Actor.SetDrawScale3D",
             "component transforms and bounds are not simulated; DrawScale3D is written");
}

// --- collision -------------------------------------------------------------
// AActor::SetCollision (SUB_826A6398 -> SUB_8245F188): three independent
// flags, each defaulting to false. The engine then updates the collision hash
// and notifies touching actors.
void n_SetCollision(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    bool col = vm.get_bool(f);
    bool block = vm.get_bool(f);
    bool ignore = vm.get_bool(f);
    vm.finish(f);
    (void)r;
    World& w = W(vm, f);
    if (!self || !w.is_live(self)) return;
    w.set_bool(self, "bCollideActors", col);
    w.set_bool(self, "bBlockActors", block);
    w.set_bool(self, "bIgnoreEncroachers", ignore);
    log_once(vm, "Engine.Actor.SetCollision",
             "the collision hash and touch/encroachment checks are not simulated; bCollideActors, "
             "bBlockActors and bIgnoreEncroachers are written");
}

// AActor::SetCollisionSize (SUB_825884C0 -> SUB_8245F9B0): writes the height
// and radius on the CylinderComponent and updates its bounds.
void n_SetCollisionSize(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    float radius = vm.get_float(f);
    float height = vm.get_float(f);
    vm.finish(f);
    (void)r;
    World& w = W(vm, f);
    if (!self || !w.is_live(self)) return;
    if (Object* comp = get_obj_ref(w, self, "CollisionComponent")) {
        set_float_on(comp, "CollisionHeight", height);
        set_float_on(comp, "CollisionRadius", radius);
    }
    log_once(vm, "Engine.Actor.SetCollisionSize",
             "collision primitives are not simulated; the height and radius are written to "
             "CollisionComponent when it exists");
}

// AActor::SetCollisionType (SUB_82588570 -> SUB_8245EA58): CollisionType and
// the display copy, then the collision update.
void n_SetCollisionType(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    uint8_t type = vm.get_byte(f);
    vm.finish(f);
    (void)r;
    World& w = W(vm, f);
    if (!self || !w.is_live(self)) return;
    set_byte(w, self, "CollisionType", type);
    log_once(vm, "Engine.Actor.SetCollisionType",
             "collision primitives are not simulated; CollisionType is written");
}

// AActor::SetTickIsDisabled (SUB_8258A800 -> SUB_82460C68): moves the actor
// between the level's ticking lists. World::tick checks the same property, so
// the flag alone is equivalent here.
void n_SetTickIsDisabled(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    bool disabled = vm.get_bool(f);
    vm.finish(f);
    (void)r;
    World& w = W(vm, f);
    if (!self || !w.is_live(self)) return;
    w.set_bool(self, "bTickIsDisabled", disabled);
}

// --- ownership and base ----------------------------------------------------
// AActor::SetOwner (SUB_82588D68 -> SUB_82461130): rejects a dead actor, a
// self/cycle base, tells the old owner LostChild, moves the actor between
// Children arrays, then tells the new owner GainedChild.
void n_SetOwner(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* new_owner = vm.get_object(f);
    vm.finish(f);
    (void)r;
    World& w = W(vm, f);
    if (!self || !w.is_live(self)) return;
    Object* old_owner = w.get_object(self, "Owner");
    if (old_owner == new_owner) return;
    for (Object* a = new_owner; a; a = w.get_object(a, "Owner"))
        if (a == self) return;  // would create an ownership cycle
    if (old_owner) {
        w.event(old_owner, "LostChild", fill_first_object_parm, &self);
        array_remove(old_owner, self);
    }
    w.set_object(self, "Owner", new_owner);
    if (new_owner) {
        array_add(new_owner, self);
        w.event(new_owner, "GainedChild", fill_first_object_parm, &self);
    }
}

// AActor::SetBase (SUB_826A64D8): forwards NewBase, NewFloor, SkelComp and
// AttachName to the C++ setter with bNotifyActor=true; only the Base property
// and the BaseChange notification are script-visible here.
void n_SetBase(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* new_base = vm.get_object(f);
    Vec3 floor{};
    vm.get_struct(f, &floor, sizeof floor);
    Object* skel = vm.get_object(f);
    Name attach = vm.get_name(f);
    vm.finish(f);
    (void)r;
    (void)floor;
    (void)skel;
    (void)attach;
    World& w = W(vm, f);
    if (!self || !w.is_live(self)) return;
    if (w.get_object(self, "Base") == new_base) return;
    w.set_object(self, "Base", new_base);
    w.event(self, "BaseChange");
    log_once(vm, "Engine.Actor.SetBase",
             "attached movement, floor offset and skeletal attachment are not simulated; Base is "
             "written and BaseChange is sent");
}

// --- queries ---------------------------------------------------------------
// AActor::IsInPersistentLevel (SUB_8258C690): the actor's outer level is
// compared with WorldInfo.PersistentLevel; the optional flag also accepts the
// loaded level of a streaming level.
void n_IsInPersistentLevel(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    bool include_streaming = vm.get_bool(f);
    if (!vm.last_parm_given()) include_streaming = false;
    vm.finish(f);
    World& w = W(vm, f);
    Object* persistent = w.world_info() ? w.world_info()->outer : nullptr;
    bool in = self && self->outer && self->outer == persistent;
    if (!in && include_streaming)
        log_once(vm, "Engine.Actor.IsInPersistentLevel",
                 "level streaming is not implemented; only the persistent level is recognised");
    if (r) put_bool(r, in);
}

// UWorldInfo::IsConsoleBuild (SUB_825853F8): true for ConsoleType 0 (Any) and
// 1 (Xbox 360); this build is the Xenon one.
void n_IsConsoleBuild(Vm& vm, Frame& f, Object*, uint8_t* r) {
    uint8_t console_type = vm.get_byte(f);
    if (!vm.last_parm_given()) console_type = 0;
    vm.finish(f);
    if (r) put_bool(r, console_type <= 1);
}

// UDecalComponent::GetDecalMaterial (SUB_8250A5F0): the DecalMaterial
// property, unchanged.
void n_GetDecalMaterial(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    Object* material = nullptr;
    if (self && self->props) {
        Property* p = class_prop(self, "DecalMaterial");
        if (p && p->pk == PropKind::Object) std::memcpy(&material, self->props + p->offset, sizeof material);
    }
    if (r) put_object(r, material);
}

// UInterpActor::SetShadowParentOnAllAttachedComponents (SUB_824FF2E0): a bare
// virtual call on the actor's components.
void n_SetShadowParentOnAllAttachedComponents(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    (void)r;
    log_once(vm, "Engine.InterpActor.SetShadowParentOnAllAttachedComponents",
             "attached components are not simulated; there is no shadow parent to set");
}

// AActor::GetLanguage (SUB_8258CEE0): forwards to the engine's language. The
// packages ship the English .int localization, and this runtime has no
// platform locale, so it reports INT.
void n_GetLanguage(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    log_once(vm, "Engine.Actor.GetLanguage",
             "no platform locale is configured; returning INT (the packages' .int locale)");
    if (r) put_str(r, "INT");
}

// AActor::SetForcedInitialReplicatedProperty (SUB_82588DF0): adds or removes an
// engine-internal property from the forced initial replication list.
void n_SetForcedInitialReplicatedProperty(Vm& vm, Frame& f, Object*, uint8_t* r) {
    Object* property = vm.get_object(f);
    bool add = vm.get_bool(f);
    vm.finish(f);
    (void)r;
    (void)property;
    (void)add;
    log_once(vm, "Engine.Actor.SetForcedInitialReplicatedProperty",
             "network replication is not implemented; the forced initial property list is not kept");
}

// UPrimitiveComponent::SetHidden (SUB_823FBB50): HiddenGame and HiddenEditor,
// then the render state update.
void n_SetComponentHidden(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    bool hidden = vm.get_bool(f);
    vm.finish(f);
    (void)r;
    if (self && self->props) {
        set_bool_on(self, "HiddenGame", hidden);
        set_bool_on(self, "HiddenEditor", hidden);
    }
    log_once(vm, "Engine.PrimitiveComponent.SetHidden",
             "render components are not simulated; HiddenGame and HiddenEditor are written");
}

// UPrimitiveComponent::SetBlockRigidBody (SUB_827AA8F0): stores the flag, then
// tells the physics body. There is no physics body here.
void n_SetBlockRigidBody(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    bool block = vm.get_bool(f);
    vm.finish(f);
    (void)r;
    if (self && self->props) set_bool_on(self, "BlockRigidBody", block);
    log_once(vm, "Engine.PrimitiveComponent.SetBlockRigidBody",
             "physics bodies are not simulated; BlockRigidBody is written");
}

// UMeshComponent::GetNumElements (SUB_823FCEC8): the number of mesh elements
// of the component's asset. No mesh asset is loaded, so there are none.
void n_GetNumElements(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    log_once(vm, "Engine.MeshComponent.GetNumElements",
             "mesh assets are not loaded; returning 0 elements");
    if (r) put_int(r, 0);
}

// UGameEffectSpeedController::QueueReset (SUB_8225FFC8): resets the game-speed
// effect queue. The controller is script state (a queue and two cursors); the
// C++ consumer that turns it into time dilation does not exist here.
void n_QueueReset(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    (void)r;
    if (self && self->props) {
        if (Property* ap = class_prop(self, "SpeedControlParaQueue")) {
            if (ap->pk == PropKind::Array) {
                auto* arr = reinterpret_cast<ScriptArray*>(self->props + ap->offset);
                Property* inner = prop_inner(ap);
                if (inner) {
                    for (int32_t i = 0; i < arr->num; ++i)
                        prop_destroy_elem(inner, static_cast<uint8_t*>(arr->data) +
                                                      size_t(i) * size_t(inner->elem_size));
                    array_resize(*arr, 0, inner->elem_size);
                }
            }
        }
        set_int_on(self, "QueueFrontIndex", 0);
        set_int_on(self, "QueueEndIndex", 0);
    }
    log_once(vm, "Engine.GameEffectSpeedController.QueueReset",
             "the game-speed effect system is not implemented; the parameter queue is cleared");
}

// AActor::ConsoleCommand (SUB_82588290): runs a console command through the
// local player's viewport, returns the command's output.
void n_ConsoleCommand(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    std::string command = vm.get_str(f);
    bool to_log = vm.get_bool(f);
    if (!vm.last_parm_given()) to_log = true;
    vm.finish(f);
    vm.log().push_back("ConsoleCommand(" + command + (to_log ? ", bWriteToLog=true" : "") + ") on " +
                       (self ? self->path() : std::string("None")) +
                       ": console output is not implemented, returning an empty string");
    if (r) put_str(r, "");
}

// AActor::GetALocalPlayerController (SUB_8258BDB8): the game engine's local
// player controller.
void n_GetALocalPlayerController(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    log_once(vm, "Engine.Actor.GetALocalPlayerController",
             "this runtime has no local player; returning None");
    if (r) put_object(r, nullptr);
}

// --- iterators -------------------------------------------------------------
// AllActors / DynamicActors (SUB_826A8768 / SUB_826A8A00): a foreach over the
// live actors that are a BaseClass; DynamicActors skips bStatic actors. The
// loop body runs through Vm::iterate, exactly like EX_DynArrayIterator.
void actor_iterator(Vm& vm, Frame& f, const char* native, bool dynamic_only) {
    World& w = W(vm, f);
    Object* base_obj = vm.get_object(f);
    uint8_t temp[sizeof(Object*)] = {0};
    Property* out_prop = nullptr;
    uint8_t* out = vm.get_ref(f, temp, &out_prop);
    Object* iface = vm.get_object(f);
    vm.finish(f);
    Class* base = base_obj && base_obj->kind == ObjKind::Class ? static_cast<Class*>(base_obj) : nullptr;
    if (iface) log_once(vm, native, "interface filtering is not implemented; only BaseClass is checked");
    const std::vector<Object*>& list = w.actors();
    size_t next = 0;
    vm.iterate(f, [&]() -> bool {
        while (next < list.size()) {
            Object* a = list[next++];
            if (!a || !w.is_live(a)) continue;
            if (base && !a->is_a(base)) continue;
            if (dynamic_only && w.get_bool(a, "bStatic")) continue;
            std::memcpy(out, &a, sizeof a);
            return true;
        }
        return false;
    });
}

void n_AllActors(Vm& vm, Frame& f, Object*, uint8_t*) {
    actor_iterator(vm, f, "Engine.Actor.AllActors", false);
}
void n_DynamicActors(Vm& vm, Frame& f, Object*, uint8_t*) {
    actor_iterator(vm, f, "Engine.Actor.DynamicActors", true);
}

// AActor::LocalPlayerControllers (SUB_826AB3C0): PlayerControllers whose
// player is local. This runtime has no game viewport or player, so the loop
// yields nothing, but it still runs the compiled loop skeleton.
void n_LocalPlayerControllers(Vm& vm, Frame& f, Object*, uint8_t*) {
    (void)W(vm, f);
    (void)vm.get_object(f);  // BaseClass
    uint8_t temp[sizeof(Object*)] = {0};
    Property* out_prop = nullptr;
    vm.get_ref(f, temp, &out_prop);
    vm.finish(f);
    log_once(vm, "Engine.Actor.LocalPlayerControllers",
             "this runtime has no local player; the loop yields no controllers");
    vm.iterate(f, []() { return false; });
}

#define NATIVE_CASE(path, fn) {path, fn}

}  // namespace

void register_engine_actor_natives(Vm& vm, World& world) {
    if (vm.world != &world) vm.log().push_back("engine natives bound to a different World than the Vm");
    struct Entry {
        const char* path;
        NativeFn fn;
    };
    static const Entry table[] = {
        NATIVE_CASE("Engine.Actor.SetLocation", n_SetLocation),
        NATIVE_CASE("Engine.Actor.SetLocationNoCheck", n_SetLocationNoCheck),
        NATIVE_CASE("Engine.Actor.SetRotation", n_SetRotation),
        NATIVE_CASE("Engine.Actor.SetPhysics", n_SetPhysics),
        NATIVE_CASE("Engine.Actor.SetHidden", n_SetHidden),
        NATIVE_CASE("Engine.Actor.SetOwner", n_SetOwner),
        NATIVE_CASE("Engine.Actor.SetCollision", n_SetCollision),
        NATIVE_CASE("Engine.Actor.SetCollisionSize", n_SetCollisionSize),
        NATIVE_CASE("Engine.Actor.SetCollisionType", n_SetCollisionType),
        NATIVE_CASE("Engine.Actor.SetTickIsDisabled", n_SetTickIsDisabled),
        NATIVE_CASE("Engine.Actor.SetBase", n_SetBase),
        NATIVE_CASE("Engine.Actor.SetDrawScale", n_SetDrawScale),
        NATIVE_CASE("Engine.Actor.SetDrawScale3D", n_SetDrawScale3D),
        NATIVE_CASE("Engine.Actor.IsInPersistentLevel", n_IsInPersistentLevel),
        NATIVE_CASE("Engine.Actor.AllActors", n_AllActors),
        NATIVE_CASE("Engine.Actor.DynamicActors", n_DynamicActors),
        NATIVE_CASE("Engine.Actor.LocalPlayerControllers", n_LocalPlayerControllers),
        NATIVE_CASE("Engine.Actor.GetALocalPlayerController", n_GetALocalPlayerController),
        NATIVE_CASE("Engine.Actor.ConsoleCommand", n_ConsoleCommand),
        NATIVE_CASE("Engine.Actor.GetLanguage", n_GetLanguage),
        NATIVE_CASE("Engine.Actor.SetForcedInitialReplicatedProperty",
                    n_SetForcedInitialReplicatedProperty),
        NATIVE_CASE("Engine.WorldInfo.IsConsoleBuild", n_IsConsoleBuild),
        NATIVE_CASE("Engine.DecalComponent.GetDecalMaterial", n_GetDecalMaterial),
        NATIVE_CASE("Engine.InterpActor.SetShadowParentOnAllAttachedComponents",
                    n_SetShadowParentOnAllAttachedComponents),
        NATIVE_CASE("Engine.PrimitiveComponent.SetBlockRigidBody", n_SetBlockRigidBody),
        NATIVE_CASE("Engine.MeshComponent.GetNumElements", n_GetNumElements),
        NATIVE_CASE("Engine.GameEffectSpeedController.QueueReset", n_QueueReset),
        NATIVE_CASE("Engine.PrimitiveComponent.SetHidden", n_SetComponentHidden),
    };
    for (const Entry& e : table)
        if (!vm.register_native(e.path, e.fn))
            vm.log().push_back(std::string("engine native not found: ") + e.path);
}

}  // namespace amr
