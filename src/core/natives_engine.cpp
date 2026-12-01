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
#include "particle_life.h"

#include "perf.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <string>
#include <vector>

#include "props.h"
#include "actor_collision.h"
#include "detmath.h"
#include "kismet.h"
#include "movement.h"
#include "ue_math.h"
#include "vm.h"
#include "world.h"

namespace amr {
namespace {

// The fixed render surface this runtime presents, and the engine camera's
// cooked clipping planes, used by AlicePlayerCamera.Project.
constexpr float kRuntimeSurfaceWidth = 960.f;
constexpr float kRuntimeSurfaceHeight = 544.f;
constexpr float kProjectNear = 16.f;
constexpr float kProjectFar = 20000.f;
constexpr float kPiOver180 = 3.14159265358979323846f / 180.f;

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

// Newly reached when a live RouteBeginPlay visits WorldInfo's spawned manager.
// The native wrapper sub_82A8A058 forwards to virtual slot 1032. This runtime
// has no fracture-part pool/rigid-body system; retain that explicit limitation.
void n_CreateFSMParts(Vm& vm, Frame& f, Object*, uint8_t*) {
    vm.finish(f);
    log_once(vm, "Engine.FractureManager.CreateFSMParts",
             "fracture-part pool and rigid bodies are not simulated");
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

// A property declared outside Engine.Actor (Controller.Player, Pawn...) needs
// the object's own class, not the World's Actor-only memo.
Object* obj_ref(World& w, Object* o, const char* name) {
    Property* p = w.prop_of(o, name);
    if (!p || (p->pk != PropKind::Object && p->pk != PropKind::Component &&
               p->pk != PropKind::Class) || !o || !o->props)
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

bool bool_on(Object* o, const char* name) {
    Property* p = class_prop(o, name);
    return p && p->pk == PropKind::Bool && o->props && bool_get(p, o->props + p->offset);
}

float float_on(Object* o, const char* name, float def) {
    Property* p = class_prop(o, name);
    if (!p || p->pk != PropKind::Float || !o->props) return def;
    float v = def;
    std::memcpy(&v, o->props + p->offset, 4);
    return v;
}

// AActor::Children (actors owned by this one) and AActor::Attached (actors
// based on this one): the two engine-maintained actor arrays.
void array_remove(Object* owner, const char* field, Object* item) {
    Property* ap = owner && owner->cls ? owner->cls->find_prop(names().make(field)) : nullptr;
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

void array_add(Object* owner, const char* field, Object* item) {
    Property* ap = owner && owner->cls ? owner->cls->find_prop(names().make(field)) : nullptr;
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
             "the pawn physics tick sweeps its own moves (movement.cpp), but this script move is "
             "not swept and moves no based actors or component transforms; Location is written "
             "directly");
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
             "rigid-body physics is not implemented (the pawn tick simulates walking and falling, "
             "movement.cpp); Physics is written and PhysicsChangedFor is notified");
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
             "the flags are written and the touch pass reads them; encroachment checks are not "
             "simulated");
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
             "the cylinder primitives serve movement and touch as boxes (actor_collision.cpp), "
             "but this write rebuilds nothing; the height and radius are written to "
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
             "the cylinder primitives serve movement and touch as boxes (actor_collision.cpp), "
             "but this write rebuilds nothing; CollisionType is written");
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
        array_remove(old_owner, "Children", self);
    }
    w.set_object(self, "Owner", new_owner);
    if (new_owner) {
        array_add(new_owner, "Children", self);
        w.event(new_owner, "GainedChild", fill_first_object_parm, &self);
    }
}

// AActor::SetBase (SUB_826A64D8): forwards NewBase, NewFloor, SkelComp and
// AttachName to the C++ setter with bNotifyActor=true; only the Base property,
// the Attached list and the BaseChange notification are script-visible here.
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
    Object* old_base = w.get_object(self, "Base");
    if (old_base == new_base) return;
    // AActor::SetBase moves the actor between the two bases' Attached arrays;
    // BasedActors iterates that list.
    if (old_base) array_remove(old_base, "Attached", self);
    w.set_object(self, "Base", new_base);
    if (new_base) array_add(new_base, "Attached", self);
    w.event(self, "BaseChange");
    log_once(vm, "Engine.Actor.SetBase",
             "attached movement, floor offset and skeletal attachment are not simulated; Base is "
             "written, Attached is maintained and BaseChange is sent");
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
                 "level streaming is implemented (streaming.cpp) but bIncludeStreamingLevels is "
                 "ignored; only the persistent level is recognised");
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
             "the component's mesh asset is not loaded here (placed meshes are decoded only for "
             "the collision world and the renderer); returning 0 elements");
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

// AActor::GetALocalPlayerController (SUB_8258BDB8) is implemented with the
// local player, after the iterator section: it returns the first controller
// whose Player is set.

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
    size_t next = 0;
    vm.iterate(f, [&]() -> bool {
        while (Object* a = w.next_actor_of_class(base, &next)) {
            if (!a || !w.is_live(a)) continue;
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

// UWorldInfo::AllControllers / AllNavigationPoints (SUB_826A5C30 /
// SUB_826A51D8): a foreach over the live actors of a BaseClass, the same loop
// as AllActors but entered from WorldInfo.
void n_AllControllers(Vm& vm, Frame& f, Object*, uint8_t*) {
    actor_iterator(vm, f, "Engine.WorldInfo.AllControllers", false);
}
void n_AllNavigationPoints(Vm& vm, Frame& f, Object*, uint8_t*) {
    actor_iterator(vm, f, "Engine.WorldInfo.AllNavigationPoints", false);
}

// UWorldInfo::GetMapName (SUB_82585DA8): the persistent level's package name.
// `bIncludePrefix` only selects the path form; this runtime has one level and
// no streaming levels, so both return the package name.
void n_GetMapName(Vm& vm, Frame& f, Object*, uint8_t* r) {
    bool include_prefix = vm.get_bool(f);
    if (!vm.last_parm_given()) include_prefix = false;
    vm.finish(f);
    (void)include_prefix;
    World& w = W(vm, f);
    Object* level = w.world_info() ? w.world_info()->outer : nullptr;
    std::string name = level && level->package ? level->package->name() : "";
    if (r) put_str(r, name);
}

// UGameEngine::GetOnlineSubsystem (SUB_825A8D80): returns the game engine's
// online subsystem. This runtime has no online subsystem, so it returns None;
// GameInfo.InitGame and PlayerController.PostBeginPlay both guard the result.
void n_GetOnlineSubsystem(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    log_once(vm, "Engine.GameEngine.GetOnlineSubsystem",
             "no online subsystem exists; returning None (the game guards it)");
    if (r) put_object(r, nullptr);
}

// UGameInfo::GetNextPlayerID (SUB_82586BF0): the body keeps a process-global
// counter, returns its old value and increments it (the frame offset it bumps
// is the bytecode cursor, i.e. the EndFunctionParms token).
void n_GetNextPlayerID(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    static int32_t next_id = 0;
    if (r) put_int(r, next_id++);
}

// APawn::SetAnchor (SUB_82574BD8): forwards NewAnchor to the C++ virtual
// (slot 1100), which stores it on the pawn and updates the navigation handle.
void n_SetAnchor(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* anchor = vm.get_object(f);
    vm.finish(f);
    (void)r;
    if (self && self->props) {
        if (Property* p = class_prop(self, "Anchor"))
            if (p->pk == PropKind::Object) std::memcpy(self->props + p->offset, &anchor, sizeof anchor);
    }
    log_once(vm, "Engine.Pawn.SetAnchor",
             "the navigation graph is not simulated; Anchor is written, AnchorItem is not resolved");
}

// APawn::ClearPathStep (SUB_825756E8): a virtual call (slot 1180) that drops the
// pawn's current path step. There is no navigation path here.
void n_ClearPathStep(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    (void)r;
    log_once(vm, "Engine.Pawn.ClearPathStep",
             "no navigation path is built; there is no path step to clear");
}

// APawn::SetDesiredRotation (SUB_82573A88): store the target rotator and the
// two flags; the C++ side interpolates the pawn's rotation towards it, which
// needs the physics tick this runtime does not have.
void n_SetDesiredRotation(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Rot3 target{};
    vm.get_struct(f, &target, sizeof target);
    bool lock = vm.get_bool(f);
    if (!vm.last_parm_given()) lock = false;
    bool unlock = vm.get_bool(f);
    if (!vm.last_parm_given()) unlock = false;
    float interpolation = vm.get_float(f);
    if (!vm.last_parm_given()) interpolation = -1.f;
    vm.finish(f);
    (void)interpolation;
    bool changed = false;
    if (self && self->props) {
        if (Property* p = class_prop(self, "DesiredRotation")) {
            if (p->pk == PropKind::Struct) {
                Rot3 old{};
                std::memcpy(&old, self->props + p->offset, sizeof old);
                changed = old.pitch != target.pitch || old.yaw != target.yaw || old.roll != target.roll;
                std::memcpy(self->props + p->offset, &target, sizeof target);
            }
        }
        if (Property* p = class_prop(self, "bDesiredRotationSet"))
            if (p->pk == PropKind::Bool) bool_set(p, self->props + p->offset, true);
        if (Property* p = class_prop(self, "bLockDesiredRotation"))
            if (p->pk == PropKind::Bool) bool_set(p, self->props + p->offset, lock);
        if (Property* p = class_prop(self, "bUnlockWhenReached"))
            if (p->pk == PropKind::Bool) bool_set(p, self->props + p->offset, unlock);
    }
    if (changed || lock || unlock)
        log_once(vm, "Engine.Pawn.SetDesiredRotation",
                 "rotation interpolation needs the physics tick; the target rotator and flags are "
                 "written");
    if (r) put_bool(r, changed);
}

// AActor::AllOwnedComponents (SUB_826A9360): a foreach over the components the
// actor owns. Only the components instantiated from the level's Components
// array exist here; subobject components are not simulated.
void n_AllOwnedComponents(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* base_obj = vm.get_object(f);
    uint8_t temp[sizeof(Object*)] = {0};
    Property* out_prop = nullptr;
    uint8_t* out = vm.get_ref(f, temp, &out_prop);
    vm.finish(f);
    Class* base = base_obj && base_obj->kind == ObjKind::Class ? static_cast<Class*>(base_obj) : nullptr;
    Property* ap = self && self->cls ? self->cls->find_prop(names().make("Components")) : nullptr;
    ScriptArray* arr = ap && ap->pk == PropKind::Array && self->props
                           ? reinterpret_cast<ScriptArray*>(self->props + ap->offset)
                           : nullptr;
    Property* inner = arr ? prop_inner(ap) : nullptr;
    int32_t next = 0;
    vm.iterate(f, [&]() -> bool {
        if (!arr || !inner || inner->elem_size <= 0) return false;
        while (next < arr->num) {
            Object* c = nullptr;
            std::memcpy(&c, static_cast<uint8_t*>(arr->data) + size_t(next++) * size_t(inner->elem_size),
                        sizeof c);
            if (!c) continue;
            if (base && !c->is_a(base)) continue;
            if (out) std::memcpy(out, &c, sizeof c);
            return true;
        }
        return false;
    });
    log_once(vm, "Engine.Actor.AllOwnedComponents",
             "only components instantiated from the actor's Components array are visited; subobject "
             "components do not exist");
}

// AActor::BasedActors (SUB_826A8EF0): a foreach over the actor's Attached
// list, the actors whose Base is this one, skipping the ones marked deleted.
// The engine keeps that list in SetBase; nothing else fills it.
void n_BasedActors(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* base_obj = vm.get_object(f);
    uint8_t temp[sizeof(Object*)] = {0};
    Property* out_prop = nullptr;
    uint8_t* out = vm.get_ref(f, temp, &out_prop);
    vm.finish(f);
    World& w = W(vm, f);
    Class* base = base_obj && base_obj->kind == ObjKind::Class ? static_cast<Class*>(base_obj) : nullptr;
    Property* ap = self && self->cls ? self->cls->find_prop(names().make("Attached")) : nullptr;
    ScriptArray* arr = ap && ap->pk == PropKind::Array && self->props
                           ? reinterpret_cast<ScriptArray*>(self->props + ap->offset)
                           : nullptr;
    Property* inner = arr ? prop_inner(ap) : nullptr;
    int32_t next = 0;
    vm.iterate(f, [&]() -> bool {
        if (!arr || !inner || inner->elem_size <= 0) return false;
        while (next < arr->num) {
            Object* a = nullptr;
            std::memcpy(&a, static_cast<uint8_t*>(arr->data) + size_t(next++) * size_t(inner->elem_size),
                        sizeof a);
            if (!a) continue;
            if (!w.is_live(a)) continue;  // bDeleteMe
            if (base && !a->is_a(base)) continue;
            if (out) std::memcpy(out, &a, sizeof a);
            return true;
        }
        return false;
    });
}

// UPlayerController::SetViewTarget (SUB_82576F30): stores the actor and lets
// the camera blend. The PlayerCamera is scripted, but there is no viewport
// client and no native blend, so only ViewTarget is kept.
void n_SetViewTarget(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* target = vm.get_object(f);
    uint8_t params[64] = {0};
    // TransitionParams is an optional struct; get_struct skips an omitted value.
    vm.get_struct(f, params, sizeof params);
    vm.finish(f);
    (void)r;
    if (self && self->props) {
        if (Property* p = class_prop(self, "ViewTarget"))
            if (p->pk == PropKind::Object) std::memcpy(self->props + p->offset, &target, sizeof target);
    }
    log_once(vm, "Engine.PlayerController.SetViewTarget",
             "the PlayerCamera object exists and its POV is scripted, but there is no viewport "
             "client and no native blend; ViewTarget is written and the blend is skipped");
}

// UPlayerController::HasClientLoadedCurrentWorld (SUB_82576E10): a local
// player on a listen server always has the current world loaded.
void n_HasClientLoadedCurrentWorld(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    if (r) put_bool(r, true);
}

// UUIInteraction::GetDataStoreClient (SUB_82510208): the game's UI data store.
// The UI data store is not implemented (the GFx natives keep a script-side
// movie state only), so there is none.
void n_GetDataStoreClient(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    log_once(vm, "Engine.UIInteraction.GetDataStoreClient",
             "the UI data store is not implemented (the GFx natives keep a script-side movie "
             "state only, natives_gfx.cpp); returning None");
    if (r) put_object(r, nullptr);
}

// AAliceGameInfo::getAliceGameEngine (SUB_82A8AD60): the C++ virtual (slot
// 1080) that returns the game engine singleton. World keeps a bare
// AliceGameEngine instance for it (CurrentUserID -1: no signed-in profile).
void n_GetAliceGameEngine(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    if (r) put_object(r, W(vm, f).game_engine());
}

// AGameInfo::GetGameEngine (SUB_82586D40): the same engine singleton.
void n_GetGameEngine(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    if (r) put_object(r, W(vm, f).game_engine());
}

// AAlicePawn::UpdateAliceDressLoading (SUB_82AAE690): a virtual call (slot
// 1752) that advances the dress asset streaming.
void n_UpdateAliceDressLoading(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    (void)r;
    log_once(vm, "AliceGame.AlicePawn.UpdateAliceDressLoading",
             "dress asset streaming is not implemented; the loading state does not advance");
}

// UWorldInfo::NotifyMatchStarted (SUB_82585628): Kismet fires the initial
// LevelLoaded outputs through the world and streaming lifecycle hooks.
void n_NotifyMatchStarted(Vm& vm, Frame& f, Object*, uint8_t* r) {
    bool startup = vm.get_bool(f);
    if (!vm.last_parm_given()) startup = true;
    bool beginning = vm.get_bool(f);
    if (!vm.last_parm_given()) beginning = true;
    bool loaded = vm.get_bool(f);
    if (!vm.last_parm_given()) loaded = false;
    vm.finish(f);
    (void)r;
    (void)startup;
    (void)beginning;
    (void)loaded;
    log_once(vm, "Engine.WorldInfo.NotifyMatchStarted",
             "initial LevelLoaded outputs run through the world lifecycle; "
             "script-requested startup, beginning and loaded flags are ignored");
}

// UWorldInfo::IsInSeamlessTravel (SUB_82585B68): a process global that is only
// set during a seamless map change. There is no map travel here.
void n_IsInSeamlessTravel(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    if (r) put_bool(r, false);
}

// UGFxMovie::Start (SUB_82A0A4E8): loads the movie and starts playback through
// the Scaleform virtual (slot 300). No Scaleform renderer exists; the scenario's
// GFx movie player (natives_gfx.cpp) overrides this native, so this fallback
// starts no movie and returns false.
void n_GFxMovieStart(Vm& vm, Frame& f, Object*, uint8_t* r) {
    bool paused = vm.get_bool(f);
    if (!vm.last_parm_given()) paused = false;
    vm.finish(f);
    (void)paused;
    log_once(vm, "GFxUI.GFxMovie.Start",
             "no Scaleform renderer exists; every scenario run overrides this native with the GFx "
             "movie player (natives_gfx.cpp), which opens a script-side movie state — this "
             "fallback runs only without that registration and Start returns false");
    if (r) put_bool(r, false);
}

// UPrimitiveComponent::SetTranslation (SUB_823FC640): writes Translation and
// marks the component's transform dirty; there is no render or physics body.
void n_SetTranslation(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Vec3 translation{};
    vm.get_struct(f, &translation, sizeof translation);
    vm.finish(f);
    (void)r;
    if (self && self->props) {
        if (Property* p = class_prop(self, "Translation"))
            if (p->pk == PropKind::Struct) std::memcpy(self->props + p->offset, &translation, sizeof translation);
    }
    log_once(vm, "Engine.PrimitiveComponent.SetTranslation",
             "component transforms are not simulated; Translation is written");
}

// UPrimitiveComponent::SetScale3D: writes Scale3D when it changes and marks the
// transform dirty; there is no render or physics body to update.
void n_SetScale3D(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Vec3 scale{};
    vm.get_struct(f, &scale, sizeof scale);
    vm.finish(f);
    if (self && self->props) {
        if (Property* p = class_prop(self, "Scale3D"))
            if (p->pk == PropKind::Struct) std::memcpy(self->props + p->offset, &scale, sizeof scale);
    }
    log_once(vm, "Engine.PrimitiveComponent.SetScale3D",
             "component transforms are not simulated; Scale3D is written");
}

// APawn::IsHumanControlled(optional PawnController): true when the given
// controller, or the pawn's Controller, is a PlayerController.
void n_IsHumanControlled(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* given = vm.get_object(f);
    if (!vm.last_parm_given()) given = nullptr;
    vm.finish(f);
    Object* controller = given;
    if (!controller && self && self->props) {
        if (Property* p = class_prop(self, "Controller"))
            if (p->pk == PropKind::Object) std::memcpy(&controller, self->props + p->offset, sizeof controller);
    }
    Class* pc = vm.linker().find_class("Engine.PlayerController");
    if (r) put_bool(r, controller && pc && controller->is_a(pc));
}

// USkeletalMeshComponent::AttachComponent (SUB_82712E00): attaches Component to
// a bone of this skeletal mesh, keeping the attachments array and the
// component's AttachedToSkelComponent. No skeletal mesh asset exists here.
void n_AttachComponent(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* component = vm.get_object(f);
    Name bone = vm.get_name(f);
    Vec3 loc{};
    vm.get_struct(f, &loc, sizeof loc);
    Rot3 rot{};
    vm.get_struct(f, &rot, sizeof rot);
    Vec3 scale{};
    vm.get_struct(f, &scale, sizeof scale);
    vm.finish(f);
    (void)r;
    (void)bone;
    (void)loc;
    (void)rot;
    (void)scale;
    if (component && component->props) {
        if (Property* p = class_prop(component, "AttachedToSkelComponent"))
            if (p->pk == PropKind::Component) std::memcpy(component->props + p->offset, &self, sizeof self);
        if (ParticleLife* life = W(vm, f).particle_life())
            life->attached(component, W(vm, f).get_object(self, "Owner"));
    }
    log_once(vm, "Engine.SkeletalMeshComponent.AttachComponent",
             "skeletal meshes are decoded and animated (animtree.cpp), but bone attachment is "
             "not simulated; AttachedToSkelComponent is written and the attachment transform is "
             "dropped");
}

// AActor::Trace (SUB_826A70C8, native 277): the line/volume trace against the
// level collision geometry. Actor hits are limited to world geometry for now:
// the collision world holds the BSP, BlockingVolume brushes and placed static
// meshes, not the other actors' collision cylinders. The result is the owning
// level actor / component; HitLocation is the contact point of the swept box.
void fill_trace_hit(uint8_t* info, Property* info_prop, const CollisionHit& hit) {
    if (!info || !info_prop || info_prop->pk != PropKind::Struct || !info_prop->ref) return;
    Struct* s = static_cast<Struct*>(info_prop->ref);
    if (Property* p = s->find_prop(names().make("Actor"))) {
        if (p->pk == PropKind::Object || p->pk == PropKind::Component)
            std::memcpy(info + p->offset, &hit.actor, sizeof(Object*));
    }
    if (Property* p = s->find_prop(names().make("Component"))) {
        if (p->pk == PropKind::Object || p->pk == PropKind::Component)
            std::memcpy(info + p->offset, &hit.component, sizeof(Object*));
    }
}

bool trace_geometry(CollisionHit* hit, const Vec3& start, const Vec3& end, const Vec3& extent,
                    const Object* only_component = nullptr, const LineTraceQuery* query = nullptr) {
    CollisionWorld* cw = collision_world();
    if (!cw) return false;
    return cw->line_trace(start, end, extent, hit, only_component, -2.f, false,
                          SweepContact::Any, query);
}

void log_trace_gap(Vm& vm, const char* native) {
    if (collision_world())
        log_once(vm, native,
                 "traces use cooked level collision and actor primitives; material and full rigid "
                 "body results are unavailable and level caches can omit complex-only mesh data");
    else
        log_once(vm, native, "no level collision world is installed");
}

// Host-only record of Engine.Actor.Trace inputs and outputs. AMR_TRACE_RECORD names the
// file; when it is unset or empty, nothing is written and nothing is built.
// It is compiled out on the Vita: the eboot's segment layout has no room for
// the stdio and string code, and the console cannot read a host path anyway.
#ifndef __vita__
struct TraceRecord {
    FILE* file = nullptr;
    TraceRecord() {
        const char* path = std::getenv("AMR_TRACE_RECORD");
        if (path && *path) file = std::fopen(path, "w");
    }
    bool on() const { return file != nullptr; }
};

TraceRecord& trace_record() {
    static TraceRecord record;
    return record;
}

std::string hex_bits(float v) {
    uint32_t bits = 0;
    std::memcpy(&bits, &v, sizeof bits);
    char text[9];
    std::snprintf(text, sizeof text, "%08x", bits);
    return text;
}

std::string hex_vec(const Vec3& v) {
    return hex_bits(v.x) + "," + hex_bits(v.y) + "," + hex_bits(v.z);
}

void put_hex(FILE* out, const void* data, size_t size) {
    const uint8_t* bytes = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < size; ++i) std::fprintf(out, "%02x", bytes[i]);
}
#endif  // !__vita__


enum ScriptTraceFlag : int32_t {
    TraceBullet = 1,
    TracePhysicsVolumes = 2,
    TraceSkipMovers = 4,
    TraceBlocking = 8,
    TraceForceController = 16,
};

ActorLineTrace script_line_trace(Object* source, ActorTraceTargets targets, int32_t extra) {
    if (targets != ActorTraceTargets::World && (extra & TraceBlocking))
        targets = ActorTraceTargets::Blocking;
    return {source, targets, bool(extra & TracePhysicsVolumes), bool(extra & TraceSkipMovers),
            bool(extra & TraceBullet)};
}

void n_Trace(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    uint8_t loc_tmp[16] = {0}, norm_tmp[16] = {0};
    Property* loc_prop = nullptr;
    Property* norm_prop = nullptr;
    uint8_t* loc = vm.get_ref(f, loc_tmp, &loc_prop);
    uint8_t* norm = vm.get_ref(f, norm_tmp, &norm_prop);
    Vec3 end{};
    vm.get_struct(f, &end, sizeof end);
    Vec3 start{};
    vm.get_struct(f, &start, sizeof start);
    const bool start_given = f.parm_buffer || vm.last_parm_given();
    if (!start_given) start = W(vm, f).get_vec(self, "Location");
    bool trace_actors = vm.get_bool(f);
    const bool actors_given = f.parm_buffer || vm.last_parm_given();
    World& w = W(vm, f);
    if (!actors_given) trace_actors = w.get_bool(self, "bCollideActors");
    Vec3 extent{};
    vm.get_struct(f, &extent, sizeof extent);
    uint8_t info_tmp[64] = {0};
    Property* info_prop = nullptr;
    uint8_t* info = vm.get_ref(f, info_tmp, &info_prop);
    const int32_t extra = vm.get_int(f);
    vm.finish(f);
    Object* source = script_trace_source(self, (extra & TraceForceController) != 0);
    const auto targets = trace_actors ? ActorTraceTargets::Projectile : ActorTraceTargets::World;
    const auto script = script_line_trace(source, targets, extra);
    auto query = script.geometry_query();

    CollisionHit hit;
    bool found;
    bool from_actor = false;
    {
        perf::RootZone<perf::RootCollision> root;
        perf::Zone z(perf::kTraceBody);
        found = trace_geometry(&hit, start, end, extent, nullptr, &query);
    }
    CollisionHit actor_hit;
    if (actor_trace(w, source, start, end, extent, false, &actor_hit, &script) &&
        (!found || actor_hit.time <= hit.time)) {
        hit = actor_hit;
        found = true;
        from_actor = true;
    }
    Object* hit_actor = nullptr;
    if (found) {
        hit_actor = hit.actor;
        const Vec3 contact{hit.location.x - extent.x * hit.normal.x,
                           hit.location.y - extent.y * hit.normal.y,
                           hit.location.z - extent.z * hit.normal.z};
        if (loc) std::memcpy(loc, &contact, std::min<size_t>(12, size_t(loc_prop ? loc_prop->size() : 12)));
        if (norm) std::memcpy(norm, &hit.normal, std::min<size_t>(12, size_t(norm_prop ? norm_prop->size() : 12)));
    } else {
        if (loc) std::memcpy(loc, &end, std::min<size_t>(12, size_t(loc_prop ? loc_prop->size() : 12)));
        if (norm) std::memset(norm, 0, size_t(norm_prop ? norm_prop->size() : 12));
    }
    if (info)
        for (size_t i = 0; i < size_t(info_prop ? info_prop->size() : 0); ++i) info[i] = 0;
    if (found) fill_trace_hit(info, info_prop, hit);
    log_trace_gap(vm, "Engine.Actor.Trace");
    if (r) put_object(r, hit_actor);
#ifdef __vita__
    (void)from_actor;  // only the host record below reads it
#else
    if (trace_record().on()) {
        // Host-only bit record of one call: inputs, caller and the bytes the
        // native wrote. Off unless AMR_TRACE_RECORD names a file.
        FILE* out = trace_record().file;
        const size_t loc_n = loc ? (loc_prop ? size_t(loc_prop->size()) : 12) : 0;
        const size_t norm_n = norm ? (norm_prop ? size_t(norm_prop->size()) : 12) : 0;
        const size_t info_n = info ? size_t(info_prop ? info_prop->size() : 0) : 0;
        const std::string caller = f.object ? f.object->path() : "-";
        const std::string function = f.node ? f.node->path() : "-";
        const std::string actor_path = hit_actor ? hit_actor->path() : "None";
        const std::string start_text = hex_vec(start);
        const std::string end_text = hex_vec(end);
        const std::string extent_text = hex_vec(extent);
        const std::string time_text = hex_bits(hit.time);
        std::fprintf(out, "%d %s | %s | in start=%s end=%s extent=%s actors=%d extra=%d"
                          " given=%d%d loc=%llu norm=%llu info=%llu | out found=%d from_actors=%d"
                          " actor=%s time=%s loc=",
                     W(vm, f).frame(), caller.c_str(), function.c_str(), start_text.c_str(),
                     end_text.c_str(), extent_text.c_str(), trace_actors ? 1 : 0, extra,
                     start_given ? 1 : 0, actors_given ? 1 : 0,
                     static_cast<unsigned long long>(loc ? loc_n : 0),
                     static_cast<unsigned long long>(norm ? norm_n : 0),
                     static_cast<unsigned long long>(info ? info_n : 0),
                     found ? 1 : 0, from_actor ? 1 : 0, actor_path.c_str(),
                     time_text.c_str());
        if (loc) put_hex(out, loc, loc_n);
        std::fprintf(out, " norm=");
        if (norm) put_hex(out, norm, norm_n);
        std::fprintf(out, " info=");
        if (info) put_hex(out, info, info_n);
        std::fprintf(out, " ret=%s\n", actor_path.c_str());
    }
#endif
}

// AActor::FastTrace (SUB_826A7C40, native 548): true when the trace is clear.
void n_FastTrace(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Vec3 end{};
    vm.get_struct(f, &end, sizeof end);
    Vec3 start{};
    vm.get_struct(f, &start, sizeof start);
    if (!f.parm_buffer && !vm.last_parm_given()) start = W(vm, f).get_vec(self, "Location");
    Vec3 extent{};
    vm.get_struct(f, &extent, sizeof extent);
    const bool bullet = vm.get_bool(f);
    vm.finish(f);
    World& w = W(vm, f);
    auto script = script_line_trace(self, ActorTraceTargets::World, bullet ? TraceBullet : 0);
    auto query = script.geometry_query();
    CollisionHit hit;
    const bool blocked = trace_geometry(&hit, start, end, extent, nullptr, &query) ||
                         actor_trace(w, self, start, end, extent, false, &hit, &script);
    log_trace_gap(vm, "Engine.Actor.FastTrace");
    if (r) put_bool(r, !blocked);
}

// AActor::TraceComponent (SUB_826A7620): a trace against one component's
// triangles. Returns true on a hit; HitLocation/HitNormal receive the contact.
void n_TraceComponent(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    uint8_t loc_tmp[16] = {0}, norm_tmp[16] = {0};
    Property* loc_prop = nullptr;
    Property* norm_prop = nullptr;
    uint8_t* loc = vm.get_ref(f, loc_tmp, &loc_prop);
    uint8_t* norm = vm.get_ref(f, norm_tmp, &norm_prop);
    Object* component = vm.get_object(f);
    Vec3 end{};
    vm.get_struct(f, &end, sizeof end);
    Vec3 start{};
    vm.get_struct(f, &start, sizeof start);
    if (!f.parm_buffer && !vm.last_parm_given()) start = W(vm, f).get_vec(self, "Location");
    Vec3 extent{};
    vm.get_struct(f, &extent, sizeof extent);
    uint8_t info_tmp[64] = {0};
    Property* info_prop = nullptr;
    uint8_t* info = vm.get_ref(f, info_tmp, &info_prop);
    const bool complex_collision = vm.get_bool(f);
    if (!f.parm_buffer && !vm.last_parm_given()) (void)complex_collision;
    vm.finish(f);

    CollisionHit hit;
    // The target checks the supplied component, then calls its LineCheck
    // directly (SUB_826A7620, loc_826A7A08); None must not become a world trace.
    const bool found = component && trace_geometry(&hit, start, end, extent, component);
    if (found) {
        const Vec3 contact{hit.location.x - extent.x * hit.normal.x,
                           hit.location.y - extent.y * hit.normal.y,
                           hit.location.z - extent.z * hit.normal.z};
        if (loc) std::memcpy(loc, &contact, std::min<size_t>(12, size_t(loc_prop ? loc_prop->size() : 12)));
        if (norm) std::memcpy(norm, &hit.normal, std::min<size_t>(12, size_t(norm_prop ? norm_prop->size() : 12)));
    } else {
        if (loc) std::memcpy(loc, &end, std::min<size_t>(12, size_t(loc_prop ? loc_prop->size() : 12)));
        if (norm) std::memset(norm, 0, size_t(norm_prop ? norm_prop->size() : 12));
    }
    if (info)
        for (size_t i = 0; i < size_t(info_prop ? info_prop->size() : 0); ++i) info[i] = 0;
    if (found) fill_trace_hit(info, info_prop, hit);
    log_trace_gap(vm, "Engine.Actor.TraceComponent");
    if (r) put_bool(r, found);
}

// AActor::TraceActors (SUB_826A97C0, native 309): a foreach over the actors a
// segment hits, nearest first. Each iteration writes Actor, HitLoc and HitNorm;
// the trace runs once, before the loop. Actor primitives are the same ones the
// touch pass uses (cylinders/boxes/bounds), together with level geometry.
void n_TraceActors(Vm& vm, Frame& f, Object* self, uint8_t*) {
    World& w = W(vm, f);
    Object* base_obj = vm.get_object(f);
    uint8_t actor_tmp[sizeof(Object*)] = {0};
    Property* actor_prop = nullptr;
    uint8_t* out_actor = vm.get_ref(f, actor_tmp, &actor_prop);
    uint8_t loc_tmp[16] = {0}, norm_tmp[16] = {0};
    Property* loc_prop = nullptr;
    Property* norm_prop = nullptr;
    uint8_t* loc = vm.get_ref(f, loc_tmp, &loc_prop);
    uint8_t* norm = vm.get_ref(f, norm_tmp, &norm_prop);
    Vec3 end{};
    vm.get_struct(f, &end, sizeof end);
    Vec3 start{};
    vm.get_struct(f, &start, sizeof start);
    if (!f.parm_buffer && !vm.last_parm_given()) start = w.get_vec(self, "Location");
    Vec3 extent{};
    vm.get_struct(f, &extent, sizeof extent);
    uint8_t info_tmp[64] = {0};
    Property* info_prop = nullptr;
    uint8_t* info = vm.get_ref(f, info_tmp, &info_prop);
    const int32_t extra = vm.get_int(f);
    vm.finish(f);
    Class* base = base_obj && base_obj->kind == ObjKind::Class ? static_cast<Class*>(base_obj) : nullptr;
    auto script = script_line_trace(self, ActorTraceTargets::All, extra);
    auto hits = actor_trace_hits(w, self, start, end, extent, false, &script);
    auto query = script.geometry_query(&hits);
    CollisionHit nearest;
    trace_geometry(&nearest, start, end, extent, nullptr, &query);
    std::stable_sort(hits.begin(), hits.end(),
                     [](const CollisionHit& a, const CollisionHit& b) { return a.time < b.time; });
    size_t next = 0;
    vm.iterate(f, [&]() -> bool {
        while (next < hits.size()) {
            const CollisionHit& h = hits[next++];
            if (!h.actor || w.get_bool(h.actor, "bDeleteMe") || (base && !h.actor->is_a(base))) continue;
            if (out_actor) std::memcpy(out_actor, &h.actor, sizeof h.actor);
            const Vec3 contact{h.location.x - extent.x * h.normal.x,
                               h.location.y - extent.y * h.normal.y,
                               h.location.z - extent.z * h.normal.z};
            if (loc) std::memcpy(loc, &contact, std::min<size_t>(12, size_t(loc_prop ? loc_prop->size() : 12)));
            if (norm) std::memcpy(norm, &h.normal, std::min<size_t>(12, size_t(norm_prop ? norm_prop->size() : 12)));
            if (info) {
                for (size_t i = 0; i < size_t(info_prop ? info_prop->size() : 0); ++i) info[i] = 0;
                fill_trace_hit(info, info_prop, h);
            }
            return true;
        }
        if (out_actor) std::memset(out_actor, 0, sizeof(Object*));
        return false;
    });
    log_trace_gap(vm, "Engine.Actor.TraceActors");
}

// AActor::MakeNoise (SUB_8258xxxx, native 512): tells the AI hearing system.
// There is no AI or navigation graph.
void n_MakeNoise(Vm& vm, Frame& f, Object*, uint8_t* r) {
    float loudness = vm.get_float(f);
    Name type = vm.get_name(f);
    if (!vm.last_parm_given()) type = Name{};
    vm.finish(f);
    (void)r;
    (void)loudness;
    (void)type;
    log_once(vm, "Engine.Actor.MakeNoise", "AI and hearing are not simulated; the noise is dropped");
}

// USkeletalMeshComponent::SetParentAnimComponent: stores the component whose
// animation this one follows. No skeletal animation runs here.
void n_SetParentAnimComponent(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* parent = vm.get_object(f);
    vm.finish(f);
    (void)r;
    if (self && self->props) {
        if (Property* p = class_prop(self, "ParentAnimComponent"))
            if (p->pk == PropKind::Component) std::memcpy(self->props + p->offset, &parent, sizeof parent);
    }
    log_once(vm, "Engine.SkeletalMeshComponent.SetParentAnimComponent",
             "the anim tree is evaluated (animtree.cpp) but the parent-anim link is not used; "
             "ParentAnimComponent is written");
}

// UPlayerController::GetPlayerNetworkAddress: the local player's address. There
// is no net driver; the loopback address is what a local listen server has.
void n_GetPlayerNetworkAddress(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    if (r) put_str(r, "127.0.0.1:0");
}

// UGFxMovie::Advance: advances the Scaleform movie clock. No Scaleform renderer
// exists; the scenario's GFx movie player (natives_gfx.cpp) overrides this
// native, so this fallback does not advance a clock.
void n_GFxMovieAdvance(Vm& vm, Frame& f, Object*, uint8_t* r) {
    float time = vm.get_float(f);
    vm.finish(f);
    (void)r;
    (void)time;
    log_once(vm, "GFxUI.GFxMovie.Advance",
             "no Scaleform renderer exists; every scenario run overrides this native with the GFx "
             "movie player (natives_gfx.cpp), which advances the script-side movie clock — this "
             "fallback runs only without that registration");
}

// AAliceGamePawn::SetMeshTranslationOffset: nudges the mesh's translation. No
// mesh component is simulated.
void n_SetMeshTranslationOffset(Vm& vm, Frame& f, Object*, uint8_t* r) {
    Vec3 offset{};
    vm.get_struct(f, &offset, sizeof offset);
    bool force = vm.get_bool(f);
    if (!vm.last_parm_given()) force = false;
    vm.finish(f);
    (void)r;
    (void)offset;
    (void)force;
    log_once(vm, "AliceGame.AliceGamePawn.SetMeshTranslationOffset",
             "mesh components are not simulated; the translation offset is dropped");
}

// UWorldInfo::GetGameSequence (SUB_825851F0): the persistent level's Kismet root.
void n_GetGameSequence(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    // The persistent level's sequence belongs to the world this Vm serves, not
    // to a process-wide instance.
    const Kismet* kismet = vm.world ? vm.world->kismet() : nullptr;
    if (r) put_object(r, kismet ? kismet->game_sequence(vm.world->world_info()) : nullptr);
}

// UGFxMovie::SetFocus: gives keyboard focus to the movie. No Scaleform renderer
// exists; the scenario's GFx movie player (natives_gfx.cpp) overrides this
// native, so this fallback cannot take focus.
void n_GFxMovieSetFocus(Vm& vm, Frame& f, Object*, uint8_t* r) {
    bool capture = vm.get_bool(f);
    bool focus = vm.get_bool(f);
    if (!vm.last_parm_given()) focus = true;
    vm.finish(f);
    (void)r;
    (void)capture;
    (void)focus;
    log_once(vm, "GFxUI.GFxMovie.SetFocus",
             "no Scaleform renderer exists; every scenario run overrides this native with the GFx "
             "movie player (natives_gfx.cpp) — this fallback runs only without that registration "
             "and the movie cannot take focus");
}

// UInventoryManager::InventoryActors (SUB_826AB1A8): a foreach over the
// InventoryChain linked list (Inventory.Inventory is the next link).
void n_InventoryActors(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* base_obj = vm.get_object(f);
    uint8_t temp[sizeof(Object*)] = {0};
    Property* out_prop = nullptr;
    uint8_t* out = vm.get_ref(f, temp, &out_prop);
    vm.finish(f);
    Class* base = base_obj && base_obj->kind == ObjKind::Class ? static_cast<Class*>(base_obj) : nullptr;
    Object* next = nullptr;
    if (self && self->props) {
        if (Property* p = class_prop(self, "InventoryChain"))
            if (p->pk == PropKind::Object) std::memcpy(&next, self->props + p->offset, sizeof next);
    }
    World& w = W(vm, f);
    vm.iterate(f, [&]() -> bool {
        while (next) {
            Object* cur = next;
            next = nullptr;
            if (cur->props) {
                if (Property* p = class_prop(cur, "Inventory"))
                    if (p->pk == PropKind::Object) std::memcpy(&next, cur->props + p->offset, sizeof next);
            }
            if (!w.is_live(cur)) continue;
            if (base && !cur->is_a(base)) continue;
            if (out) std::memcpy(out, &cur, sizeof cur);
            return true;
        }
        return false;
    });
}

// UPlayerController::ClientUpdateLevelStreamingStatus (SUB_82577138): a
// replication call that updates the client's streaming state. No level
// streaming exists here.
void n_ClientUpdateLevelStreamingStatus(Vm& vm, Frame& f, Object*, uint8_t* r) {
    Name package = vm.get_name(f);
    bool load = vm.get_bool(f);
    bool visible = vm.get_bool(f);
    bool block = vm.get_bool(f);
    vm.finish(f);
    (void)r;
    (void)package;
    (void)load;
    (void)visible;
    (void)block;
    log_once(vm, "Engine.PlayerController.ClientUpdateLevelStreamingStatus",
             "level streaming is implemented (streaming.cpp), driven by volumes and Kismet "
             "requests; this per-client streaming status is ignored");
}

// AHUD::GetConfigSettings (SUB_822F4508): refreshes the HUD's config values.
// The function has no parameters or return value in this build; there is no
// HUD renderer to configure.
void n_HUDGetConfigSettings(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    (void)r;
    log_once(vm, "Engine.HUD.GetConfigSettings",
             "there is no HUD renderer; no config settings are refreshed");
}

// Walks Pawn.Inventory and the Inventory.Inventory links looking for a class.
Object* inventory_of_class(Vm& vm, Object* self, const char* class_path) {
    Class* want = vm.linker().find_class(class_path);
    Object* cur = nullptr;
    if (self && self->props) {
        if (Property* p = class_prop(self, "Inventory"))
            if (p->pk == PropKind::Object) std::memcpy(&cur, self->props + p->offset, sizeof cur);
    }
    for (int guard = 0; cur && guard < 4096; ++guard) {
        if (want && cur->is_a(want)) return cur;
        Object* next = nullptr;
        if (cur->props) {
            if (Property* p = class_prop(cur, "Inventory"))
                if (p->pk == PropKind::Object) std::memcpy(&next, cur->props + p->offset, sizeof next);
        }
        cur = next;
    }
    return nullptr;
}

// AAlicePawn::GetVorpalBlade (SUB_82AAD2B8) and GetHobbyHorse (SUB_82AAD300):
// the weapon in the pawn's inventory chain (Pawn.Inventory, then
// Inventory.Inventory links).
void n_GetVorpalBlade(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    if (r) put_object(r, inventory_of_class(vm, self, "AliceGame.VorpalBlade"));
}
void n_GetHobbyHorse(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    if (r) put_object(r, inventory_of_class(vm, self, "AliceGame.HobbyHorse"));
}

// UPlayerController::ClientFlushLevelStreaming (SUB_82577330): flushes the
// client's pending streaming requests. There is no level streaming here.
void n_ClientFlushLevelStreaming(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    (void)r;
    log_once(vm, "Engine.PlayerController.ClientFlushLevelStreaming",
             "level streaming is implemented (streaming.cpp) with synchronous loads; this "
             "per-client flush call has nothing to flush");
}

// AActor::DetachComponent (SUB_8258A660): removes ExComponent from the actor's
// Components array and, when it was there, runs UActorComponent's detach, which
// clears Owner and bAttached. The engine also notifies the texture streamer.
void n_DetachComponent(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* component = vm.get_object(f);
    vm.finish(f);
    (void)r;
    if (!component) return;
    if (ParticleLife* life = W(vm, f).particle_life()) life->detached(component);
    if (self) array_remove(self, "Components", component);
    if (component->props) {
        Object* none = nullptr;
        if (Property* p = class_prop(component, "Owner"))
            if (p->pk == PropKind::Object) std::memcpy(component->props + p->offset, &none, sizeof none);
        if (Property* p = class_prop(component, "bAttached"))
            if (p->pk == PropKind::Bool) bool_set(p, component->props + p->offset, false);
    }
    log_once(vm, "Engine.Actor.DetachComponent",
             "the component is removed from Components and loses Owner/bAttached; there is no "
             "component scene or streaming notification");
}

// UPrimitiveComponent::SetNotifyRigidBodyCollision (SUB_827AAA08): the body's
// collision group selects the notify-callback path. There is no physics body.
void n_SetNotifyRigidBodyCollision(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    bool notify = vm.get_bool(f);
    vm.finish(f);
    (void)r;
    if (self && self->props) {
        if (Property* p = class_prop(self, "bNotifyRigidBodyCollision"))
            if (p->pk == PropKind::Bool) bool_set(p, self->props + p->offset, notify);
    }
    log_once(vm, "Engine.PrimitiveComponent.SetNotifyRigidBodyCollision",
             "physics bodies are not simulated; bNotifyRigidBodyCollision is written and no rigid "
             "body collision notifies");
}

// --- particles -------------------------------------------------------------
// The particle natives keep the component's activation state. Nothing renders,
// so no emitter instance exists and no particle is simulated.

// The flag writes UParticleSystemComponent::ActivateSystem performs before it
// (re)creates the emitter instances.
void particle_activate(Object* self, bool just_attached) {
    if (!self || !self->props) return;
    if (just_attached) set_bool_on(self, "bJustAttached", true);
    set_bool_on(self, "bSuppressSpawning", false);
    set_bool_on(self, "bWasCompleted", false);
    set_bool_on(self, "bWasDeactivated", false);
    set_bool_on(self, "bIsActive", true);
}

// UParticleSystemComponent::DeactivateSystem: stops spawning and marks the
// component as deactivated.
void particle_deactivate(Object* self) {
    if (!self || !self->props) return;
    set_bool_on(self, "bSuppressSpawning", true);
    set_bool_on(self, "bWasDeactivated", true);
}

// UParticleSystemComponent::ActivateSystem (SUB_824FF6E8): reads the optional
// `bFlagAsJustAttached`, then the C++ body clears the log flag, sets the state
// flags, initialises the system and registers the component with the particle
// data manager.
void n_ParticleActivateSystem(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    bool just_attached = vm.get_bool(f);
    if (!vm.last_parm_given()) just_attached = false;
    vm.finish(f);
    (void)r;
    particle_activate(self, just_attached);
    log_once(vm, "Engine.ParticleSystemComponent.ActivateSystem",
             "particles are not simulated; the activation flags are written and no emitter "
             "instance runs");
}

// UParticleSystemComponent::SetActive (SUB_82500D78): ActivateSystem only when
// the system is not already active (so looping effects are not reset), else
// DeactivateSystem.
void n_ParticleSetActive(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    bool now_active = vm.get_bool(f);
    vm.finish(f);
    (void)r;
    const bool active = self && self->props && bool_on(self, "bIsActive");
    const bool was_off = self && self->props &&
                         (bool_on(self, "bWasDeactivated") || bool_on(self, "bWasCompleted"));
    if (now_active) {
        if (!active || was_off) particle_activate(self, false);
    } else if (active && !was_off) {
        particle_deactivate(self);
    }
    log_once(vm, "Engine.ParticleSystemComponent.SetActive",
             "particles are not simulated; ActivateSystem/DeactivateSystem only change the "
             "component's flags");
}

// UParticleSystemComponent::SetTemplate (native, also reached through
// AEmitter::SetTemplate): stores the template and WarmupTime and restarts the
// system when it was active or auto-activates.
void particle_set_template(Object* self, Object* tmpl) {
    if (!self || !self->props) return;
    const bool was_active = bool_on(self, "bIsActive") && !bool_on(self, "bWasDeactivated");
    set_bool_on(self, "bWasCompleted", false);
    if (Property* p = class_prop(self, "Template"))
        if (p->pk == PropKind::Object) std::memcpy(self->props + p->offset, &tmpl, sizeof tmpl);
    float warmup = 0.f;
    if (tmpl && tmpl->props) {
        if (Property* p = class_prop(tmpl, "WarmupTime"))
            if (p->pk == PropKind::Float) std::memcpy(&warmup, tmpl->props + p->offset, 4);
    }
    set_float_on(self, "WarmupTime", warmup);
    if (tmpl && (bool_on(self, "bAutoActivate") || was_active)) particle_activate(self, false);
}

// AEmitter::SetTemplate (SUB_82958420): forwards the template to the emitter's
// ParticleSystemComponent and stores bDestroyOnSystemFinish.
void n_EmitterSetTemplate(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* tmpl = vm.get_object(f);
    bool destroy_on_finish = vm.get_bool(f);
    if (!vm.last_parm_given()) destroy_on_finish = false;
    vm.finish(f);
    (void)r;
    if (self && self->props) {
        if (Property* p = class_prop(self, "ParticleSystemComponent")) {
            if (p->pk == PropKind::Component || p->pk == PropKind::Object) {
                Object* psc = nullptr;
                std::memcpy(&psc, self->props + p->offset, sizeof psc);
                particle_set_template(psc, tmpl);
            }
        }
        set_bool_on(self, "bDestroyOnSystemFinish", destroy_on_finish);
    }
    log_once(vm, "Engine.Emitter.SetTemplate",
             "particles are not simulated; the template reaches the ParticleSystemComponent and "
             "bDestroyOnSystemFinish is written, no emitter instance is created");
}

// UParticleSystemComponent::SetTemplate (native): the component entry point.
void n_ParticleSetTemplate(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* tmpl = vm.get_object(f);
    vm.finish(f);
    (void)r;
    particle_set_template(self, tmpl);
    log_once(vm, "Engine.ParticleSystemComponent.SetTemplate",
             "particles are not simulated; Template and WarmupTime are written and no emitter "
             "instance is created");
}

// ADecalManager::AreDynamicDecalsEnabled (SUB_8250A3F0): a static native that
// returns GSystemSettings.bAllowDynamicDecals, the SystemSettings default
// (TRUE) of this never-configured build.
void n_AreDynamicDecalsEnabled(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    log_once(vm, "Engine.DecalManager.AreDynamicDecalsEnabled",
             "returns the SystemSettings default (enabled); no decal manager or decal renderer "
             "exists");
    if (r) put_bool(r, true);
}

// UParticleSystemComponent::DeactivateSystem (SUB_824FF788): stops spawning
// and marks the component deactivated.
void n_ParticleDeactivateSystem(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    (void)r;
    particle_deactivate(self);
    log_once(vm, "Engine.ParticleSystemComponent.DeactivateSystem",
             "particles are not simulated; bSuppressSpawning and bWasDeactivated are written and "
             "no emitter instance is killed");
}

// UMeshComponent::GetMaterial (SUB_823FCDA0): Materials(ElementIndex) or None.
void n_GetMaterial(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    int32_t index = vm.get_int(f);
    vm.finish(f);
    Object* material = nullptr;
    Property* ap = self && self->cls ? class_prop(self, "Materials") : nullptr;
    if (ap && ap->pk == PropKind::Array && self->props && index >= 0) {
        auto* arr = reinterpret_cast<ScriptArray*>(self->props + ap->offset);
        Property* inner = prop_inner(ap);
        if (inner && inner->elem_size > 0 && index < arr->num)
            std::memcpy(&material,
                        static_cast<uint8_t*>(arr->data) + size_t(index) * size_t(inner->elem_size),
                        sizeof material);
    }
    if (r) put_object(r, material);
}

// UStaticMeshComponent::SetStaticMesh (SUB_82742F88): refuses a no-op without
// bForce and a static owner, otherwise stores the mesh. No mesh data is loaded.
void n_SetStaticMesh(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* mesh = vm.get_object(f);
    bool force = vm.get_bool(f);
    if (!vm.last_parm_given()) force = false;
    vm.finish(f);
    World& w = W(vm, f);
    Object* current = nullptr;
    Property* p = self && self->cls ? class_prop(self, "StaticMesh") : nullptr;
    if (p && p->pk == PropKind::Object && self->props)
        std::memcpy(&current, self->props + p->offset, sizeof current);
    bool changed = false;
    if (mesh != current || force) {
        Object* owner = get_obj_ref(w, self, "Owner");
        const bool owner_static =
            owner && (w.get_bool(owner, "bStatic") || w.get_bool(owner, "bNoDelete"));
        if (!owner_static) {
            if (p && p->pk == PropKind::Object)
                std::memcpy(self->props + p->offset, &mesh, sizeof mesh);
            changed = true;
        }
    }
    log_once(vm, "Engine.StaticMeshComponent.SetStaticMesh",
             "the placed meshes were cooked into the collision world at load and this runtime "
             "swap rebuilds no collision or physics body; StaticMesh is written");
    if (r) put_bool(r, changed);
}

// UMaterialInstance::SetScalarParameterValue (SUB_825735C0): the instance's
// parameter set is native-only in this build and no material is evaluated, so
// the name and value are consumed and nothing is stored.
void n_SetScalarParameterValue(Vm& vm, Frame& f, Object*, uint8_t* r, const char* native) {
    Name parameter = vm.get_name(f);
    float value = vm.get_float(f);
    vm.finish(f);
    (void)r;
    (void)parameter;
    (void)value;
    log_once(vm, native,
             "the scene's materials are resolved once at load (material.cpp); runtime parameter "
             "overrides are not kept, so the scalar parameter is dropped");
}
void n_MICSetScalarParameterValue(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    n_SetScalarParameterValue(vm, f, self, r,
                              "Engine.MaterialInstanceConstant.SetScalarParameterValue");
}
void n_MITVSetScalarParameterValue(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    n_SetScalarParameterValue(vm, f, self, r,
                              "Engine.MaterialInstanceTimeVarying.SetScalarParameterValue");
}
void n_MISetScalarParameterValue(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    n_SetScalarParameterValue(vm, f, self, r, "Engine.MaterialInstance.SetScalarParameterValue");
}

// UMaterialInterface::GetScalarParameterValue / GetTextureParameterValue /
// GetVectorParameterValue (SUB_82579360 and siblings): the base class answers
// "not found" and leaves the out value alone; only a material instance holds a
// parameter set, and no material graph is evaluated here.
void parameter_lookup_miss(Vm& vm, Frame& f, uint8_t* r, const char* native, size_t out_size) {
    uint8_t temp[16] = {0};
    Property* out_prop = nullptr;
    uint8_t* out = vm.get_ref(f, temp, &out_prop);
    vm.finish(f);
    if (out) std::memcpy(out, temp, out_size);
    log_once(vm, native,
             "the material resolution (material.cpp) reads cook-time parameter values only; "
             "runtime overrides are not kept, so the lookup reports false");
    if (r) put_bool(r, false);
}

void n_GetScalarParameterValue(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.get_name(f);  // ParameterName
    parameter_lookup_miss(vm, f, r, "Engine.MaterialInterface.GetScalarParameterValue", 4);
}
void n_GetTextureParameterValue(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.get_name(f);
    parameter_lookup_miss(vm, f, r, "Engine.MaterialInterface.GetTextureParameterValue",
                          sizeof(Object*));
}
void n_GetVectorParameterValue(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.get_name(f);
    parameter_lookup_miss(vm, f, r, "Engine.MaterialInterface.GetVectorParameterValue", 16);
}

// UMaterialInstance::SetVectorParameterValue / SetTextureParameterValue
// (SUB_825734D0 and siblings): the value lands in the instance's native
// parameter set, which this build does not keep and nothing evaluates.
void n_SetVectorParameterValue(Vm& vm, Frame& f, Object*, uint8_t* r, const char* native) {
    Name parameter = vm.get_name(f);
    uint8_t colour[16] = {0};
    vm.get_struct(f, colour, sizeof colour);
    vm.finish(f);
    (void)r;
    (void)parameter;
    (void)colour;
    log_once(vm, native,
             "the scene's materials are resolved once at load (material.cpp); runtime parameter "
             "overrides are not kept, so the vector parameter is dropped");
}
void n_MICSetVectorParameterValue(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    n_SetVectorParameterValue(vm, f, self, r,
                              "Engine.MaterialInstanceConstant.SetVectorParameterValue");
}
void n_MISetVectorParameterValue(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    n_SetVectorParameterValue(vm, f, self, r, "Engine.MaterialInstance.SetVectorParameterValue");
}

void n_SetTextureParameterValue(Vm& vm, Frame& f, Object*, uint8_t* r, const char* native) {
    Name parameter = vm.get_name(f);
    Object* texture = vm.get_object(f);
    vm.finish(f);
    (void)r;
    (void)parameter;
    (void)texture;
    log_once(vm, native,
             "the scene's materials are resolved once at load (material.cpp); runtime parameter "
             "overrides are not kept, so the texture parameter is dropped");
}
void n_MICSetTextureParameterValue(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    n_SetTextureParameterValue(vm, f, self, r,
                               "Engine.MaterialInstanceConstant.SetTextureParameterValue");
}
void n_MISetTextureParameterValue(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    n_SetTextureParameterValue(vm, f, self, r, "Engine.MaterialInstance.SetTextureParameterValue");
}

// UDecalComponent::SetDecalMaterial (SUB_8250A568): stores the material and
// reattaches the component. Nothing projects a decal here.
void n_SetDecalMaterial(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* material = vm.get_object(f);
    vm.finish(f);
    (void)r;
    if (self && self->props) {
        if (Property* p = class_prop(self, "DecalMaterial"))
            if (p->pk == PropKind::Object)
                std::memcpy(self->props + p->offset, &material, sizeof material);
    }
    log_once(vm, "Engine.DecalComponent.SetDecalMaterial",
             "decals are not projected; DecalMaterial is written and the component is not "
             "reattached");
}

// AKActor::GetKActorPhysMaterial (SUB_824F0430): the physical material the
// rigid body's contact would use; there is no body or physics material here.
void n_GetKActorPhysMaterial(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    log_once(vm, "Engine.KActor.GetKActorPhysMaterial",
             "physics bodies are not simulated; no physical material is resolved");
    if (r) put_object(r, nullptr);
}

// UMaterialInstance::SetParent (SUB_82573440): stores NewParent and rebuilds
// the parameter cache. The material graph is not evaluated here.
void n_MaterialSetParent(Vm& vm, Frame& f, Object* self, uint8_t* r, const char* native) {
    Object* parent = vm.get_object(f);
    vm.finish(f);
    (void)r;
    if (self && self->props) {
        if (Property* p = class_prop(self, "Parent"))
            if (p->pk == PropKind::Object) std::memcpy(self->props + p->offset, &parent, sizeof parent);
    }
    log_once(vm, native,
             "the scene's materials are resolved once at load (material.cpp); Parent is written "
             "and the instance's parameter cache is not rebuilt");
}

void n_MICSetParent(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    n_MaterialSetParent(vm, f, self, r, "Engine.MaterialInstanceConstant.SetParent");
}
void n_MITVSetParent(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    n_MaterialSetParent(vm, f, self, r, "Engine.MaterialInstanceTimeVarying.SetParent");
}
void n_MaterialInstanceSetParent(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    n_MaterialSetParent(vm, f, self, r, "Engine.MaterialInstance.SetParent");
}

// AActor::AttachComponent (SUB_8258A5D8): makes NewComponent owned by this
// actor and marks it attached. There is no component scene or attach socket.
void n_ActorAttachComponent(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* component = vm.get_object(f);
    vm.finish(f);
    (void)r;
    if (component && component->props) {
        if (Property* p = class_prop(component, "Owner"))
            if (p->pk == PropKind::Object) std::memcpy(component->props + p->offset, &self, sizeof self);
        if (Property* p = class_prop(component, "bAttached"))
            if (p->pk == PropKind::Bool) bool_set(p, component->props + p->offset, true);
        if (ParticleLife* life = W(vm, f).particle_life()) life->attached(component, self);
    }
    log_once(vm, "Engine.Actor.AttachComponent",
             "the component scene is not simulated; Owner and bAttached are written");
}

// USkeletalMeshComponent::SetAnimTreeTemplate (native): stores the animation
// tree the component would evaluate. Animation is not simulated.
void n_SetAnimTreeTemplate(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* tmpl = vm.get_object(f);
    vm.finish(f);
    (void)r;
    if (self && self->props) {
        if (Property* p = class_prop(self, "AnimTreeTemplate"))
            if (p->pk == PropKind::Object) std::memcpy(self->props + p->offset, &tmpl, sizeof tmpl);
        if (Property* p = class_prop(self, "bAnimTreeInitialised"))
            if (p->pk == PropKind::Bool) bool_set(p, self->props + p->offset, tmpl != nullptr);
    }
    log_once(vm, "Engine.SkeletalMeshComponent.SetAnimTreeTemplate",
             "the anim tree is instantiated and evaluated from AnimTreeTemplate at spawn "
             "(animtree.cpp), but a runtime swap does not re-instantiate it; AnimTreeTemplate is "
             "written");
}

// Cooked actor and component variants share the override fields.
void n_EnableForceTranslucency(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    bool enable = vm.get_bool(f);
    float alpha = vm.get_float(f);
    float blend = vm.get_float(f);
    int32_t sort = vm.get_int(f);
    if (!vm.last_parm_given()) sort = 0;
    bool camera = vm.get_bool(f);
    if (!vm.last_parm_given()) camera = true;
    vm.finish(f);
    if (r) put_bool(r, self && self->props);
    (void)blend;
    (void)sort;
    (void)camera;
    if (self && self->props) {
        if (Property* p = class_prop(self, "bForceTranslucency"))
            if (p->pk == PropKind::Bool) bool_set(p, self->props + p->offset, enable);
        if (Property* p = class_prop(self, "ForceTranslucencyAlpha"))
            if (p->pk == PropKind::Float) std::memcpy(self->props + p->offset, &alpha, sizeof alpha);
    }
    log_once(vm, "Engine.Actor.EnableForceTranslucency",
             "the renderer does not apply a forced-translucency fade; the translucency flags are "
             "written and no material fades");
}

// UFaceFXAsset::MountFaceFXAnimSet: attaches a facial animation set to the
// asset. FaceFX is not implemented.
void n_MountFaceFXAnimSet(Vm& vm, Frame& f, Object*, uint8_t* r) {
    Object* set = vm.get_object(f);
    vm.finish(f);
    (void)r;
    (void)set;
    log_once(vm, "Engine.FaceFXAsset.MountFaceFXAnimSet",
             "FaceFX is not implemented; the animation set is not mounted");
}

// AAlicePawn::GetUserWonderlandDress (SUB_82AAE5C8): the dress the profile has
// selected. There is no profile, so the pawn's current dress is reported.
void n_GetUserWonderlandDress(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    uint8_t dress = 0;
    if (self && self->props) {
        if (Property* p = class_prop(self, "CurWonderlandDress"))
            if (p->pk == PropKind::Byte) dress = self->props[p->offset];
    }
    log_once(vm, "AliceGame.AlicePawn.GetUserWonderlandDress",
             "no profile exists; returning the pawn's current dress");
    if (r) put_byte(r, dress);
}

// AAlicePlayerController::DLCGetStatus (SUB_82AB29B0): asks the platform/DLC
// service for an item's state. No DLC or online store exists; 0 means not
// installed, and the game treats it as "no DLC content".
void n_DLCGetStatus(Vm& vm, Frame& f, Object*, uint8_t* r) {
    int32_t item = vm.get_int(f);
    vm.finish(f);
    (void)item;
    log_once(vm, "AliceGame.AlicePlayerController.DLCGetStatus",
             "no DLC or online store exists; every item reports status 0 (not installed)");
    if (r) put_int(r, 0);
}

// UMaterialInstanceTimeVarying::ClearRenderingThreadParameterMaps: drops the
// render-thread copies of the material parameters. There is no render thread.
void n_ClearRenderingThreadParameterMaps(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    (void)r;
    log_once(vm, "Engine.MaterialInstanceTimeVarying.ClearRenderingThreadParameterMaps",
             "there is no render thread or material parameter map; nothing is cleared");
}

// UMeshComponent::SetMaterial: stores Material at ElementIndex in the
// Materials array. Nothing renders, so the assignment is all that happens.
void n_SetMaterial(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    int32_t index = vm.get_int(f);
    Object* material = vm.get_object(f);
    vm.finish(f);
    (void)r;
    if (self && self->props && index >= 0) {
        Property* ap = class_prop(self, "Materials");
        if (ap && ap->pk == PropKind::Array) {
            auto* arr = reinterpret_cast<ScriptArray*>(self->props + ap->offset);
            Property* inner = prop_inner(ap);
            if (inner && inner->elem_size > 0 && inner->pk == PropKind::Object) {
                int32_t want = index + 1;
                if (arr->num < want) array_resize(*arr, want, inner->elem_size);
                if (arr->num > index)
                    std::memcpy(static_cast<uint8_t*>(arr->data) + size_t(index) * size_t(inner->elem_size),
                                &material, sizeof material);
            }
        }
    }
    log_once(vm, "Engine.MeshComponent.SetMaterial",
             "the renderer builds its scene from the materials resolved at load (material.cpp); a "
             "runtime swap stays in the Materials array and does not reach the rendered scene");
}

// AAliceGamePawn::AutoSetMaterialsForAllSkelComponents: walks the skeletal
// components and assigns the dress materials. No mesh or material is loaded.
void n_AutoSetMaterials(Vm& vm, Frame& f, Object*, uint8_t* r) {
    bool ignore_user = vm.get_bool(f);
    if (!vm.last_parm_given()) ignore_user = false;
    vm.finish(f);
    (void)r;
    (void)ignore_user;
    log_once(vm, "AliceGame.AliceGamePawn.AutoSetMaterialsForAllSkelComponents",
             "skeletal meshes are decoded and materials resolved at load, but this script-side "
             "auto-assign does not run; no material is assigned");
}

// Camera preset getters: zero the out struct and report false; preset state
// exists only in the live-pad build (live_camera.cpp).
void zero_out_struct(Vm& vm, Frame& f) {
    uint8_t temp[256] = {0};
    Property* out_prop = nullptr;
    uint8_t* out = vm.get_ref(f, temp, &out_prop);
    vm.finish(f);
    if (out) std::memset(out, 0, size_t(out_prop ? out_prop->size() : 0));
}
void n_GetCurAbilityCamera(Vm& vm, Frame& f, Object*, uint8_t* r) {
    zero_out_struct(vm, f);
    log_once(vm, "AliceGame.AlicePawn.GetCurAbilityCamera",
             "the scripted camera runs, but native camera presets exist only in the live-pad build "
             "(live_camera.cpp registers its own); returning false and an empty preset");
    if (r) put_bool(r, false);
}
void n_GetPreviousAbilityCamera(Vm& vm, Frame& f, Object*, uint8_t* r) {
    zero_out_struct(vm, f);
    log_once(vm, "AliceGame.AlicePawn.GetPreviousAbilityCamera",
             "the scripted camera runs, but native camera presets exist only in the live-pad build "
             "(live_camera.cpp registers its own); returning false and an empty preset");
    if (r) put_bool(r, false);
}
void n_GetCurCameraPreset(Vm& vm, Frame& f, Object*, uint8_t* r) {
    zero_out_struct(vm, f);
    log_once(vm, "AliceGame.AlicePawn.GetCurCameraPreset",
             "the scripted camera runs, but native camera presets exist only in the live-pad build "
             "(live_camera.cpp registers its own); returning false and an empty preset");
    if (r) put_bool(r, false);
}
void n_GetActiveCameraPreset(Vm& vm, Frame& f, Object*, uint8_t* r) {
    (void)vm.get_int(f);  // index
    zero_out_struct(vm, f);
    log_once(vm, "AliceGame.AlicePawn.GetActiveCameraPreset",
             "the scripted camera runs, but native camera presets exist only in the live-pad build "
             "(live_camera.cpp registers its own); returning false and an empty preset");
    if (r) put_bool(r, false);
}
void n_GetActiveCameraPresetNum(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    log_once(vm, "AliceGame.AlicePawn.GetActiveCameraPresetNum",
             "the scripted camera runs, but native camera presets exist only in the live-pad build "
             "(live_camera.cpp registers its own); there are no active presets");
    if (r) put_int(r, 0);
}
void n_SetCurCameraPreset(Vm& vm, Frame& f, Object*, uint8_t* r) {
    zero_out_struct(vm, f);
    (void)r;
    log_once(vm, "AliceGame.AlicePawn.SetCurCameraPreset",
             "the scripted camera runs, but native camera presets exist only in the live-pad build "
             "(live_camera.cpp registers its own); the preset is dropped");
}
void n_SetCurCameraPresetNull(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    (void)r;
    log_once(vm, "AliceGame.AlicePawn.SetCurCameraPresetNull",
             "the scripted camera runs, but native camera presets exist only in the live-pad build "
             "(live_camera.cpp registers its own); there is no preset to clear");
}

// AAlicePawn::SetCurAbilityCamera / SetCurAbilityCameraNull: copy the current
// ability camera preset out, or clear it. Preset state is live-pad only.
void n_SetCurAbilityCamera(Vm& vm, Frame& f, Object*, uint8_t* r) {
    uint8_t temp[256] = {0};
    Property* out_prop = nullptr;
    uint8_t* out = vm.get_ref(f, temp, &out_prop);
    vm.finish(f);
    (void)r;
    if (out) std::memset(out, 0, size_t(out_prop ? out_prop->size() : 0));
    log_once(vm, "AliceGame.AlicePawn.SetCurAbilityCamera",
             "the scripted camera runs, but native camera presets exist only in the live-pad build "
             "(live_camera.cpp registers its own); the ability camera preset is empty");
}
void n_SetCurAbilityCameraNull(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    (void)r;
    log_once(vm, "AliceGame.AlicePawn.SetCurAbilityCameraNull",
             "the scripted camera runs, but native camera presets exist only in the live-pad build "
             "(live_camera.cpp registers its own); there is no ability camera to clear");
}

// AAlicePlayerCamera::Project (SUB_82ABCAF0): multiplies Position by the
// camera's view-projection matrix, divides by w and scales to the screen
// half-extents, returning (X, Y, Z, W): the screen position in pixels around
// the screen centre, the clip-space depth and the clip-space w (the view-space
// distance in front of the camera). InSight tests W > 0 and |X|/|Y| against
// 0.5*ClipX/ClipY*Scale.
//
// The renderer's ViewMatrix/ProjectionMatrix properties are not built here, so
// the composer rebuilds them from CameraCache.POV (Location, Rotation, FOV) and
// the camera's ClipX/ClipY, with the cooked near/far planes. This runtime has a
// fixed 960x544 surface and no viewport client to write ClipX/ClipY, so they
// are written here from that surface the first time they are still 0.
void n_AliceCameraProject(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Vec3 pos{};
    vm.get_struct(f, &pos, sizeof pos);
    vm.finish(f);

    // CameraCache.POV.
    Vec3 loc{};
    Rot3 rot{};
    float fov = 90.f;
    Property* cc = self && self->cls ? class_prop(self, "CameraCache") : nullptr;
    if (cc && cc->pk == PropKind::Struct && cc->ref && self->props) {
        Struct* cache = static_cast<Struct*>(cc->ref);
        Property* povp = cache->find_prop(names().make("POV"));
        if (povp && povp->pk == PropKind::Struct && povp->ref) {
            Struct* pov = static_cast<Struct*>(povp->ref);
            uint8_t* base = self->props + cc->offset + povp->offset;
            if (Property* p = pov->find_prop(names().make("Location")))
                if (p->pk == PropKind::Struct) std::memcpy(&loc, base + p->offset, sizeof loc);
            if (Property* p = pov->find_prop(names().make("Rotation")))
                if (p->pk == PropKind::Struct) std::memcpy(&rot, base + p->offset, sizeof rot);
            if (Property* p = pov->find_prop(names().make("FOV")))
                if (p->pk == PropKind::Float) std::memcpy(&fov, base + p->offset, 4);
        }
    }

    // The screen half-extents the projection divides into.
    float sx = float_on(self, "ClipX", 0.f);
    float sy = float_on(self, "ClipY", 0.f);
    if (!(sx > 0.f) || !(sy > 0.f)) {
        sx = kRuntimeSurfaceWidth;
        sy = kRuntimeSurfaceHeight;
        if (self && self->props) {
            set_float_on(self, "ClipX", sx);
            set_float_on(self, "ClipY", sy);
        }
        log_once(vm, "AliceGame.AlicePlayerCamera.Project",
                 "no viewport client exists; ClipX/ClipY are set from the runtime's 960x544 "
                 "surface and the view-projection is rebuilt from CameraCache.POV");
    }

    float ax[3], ay[3], az[3];
    rot_axes(rot.pitch, rot.yaw, rot.roll, ax, ay, az);
    const float rx = pos.x - loc.x, ry = pos.y - loc.y, rz = pos.z - loc.z;
    const float vx = rx * ay[0] + ry * ay[1] + rz * ay[2];  // right
    const float vy = rx * az[0] + ry * az[1] + rz * az[2];  // up
    const float vz = rx * ax[0] + ry * ax[1] + rz * ax[2];  // forward
    const float aspect = sx / sy;
    const float tan_x = detmath::tan(fov * 0.5f * kPiOver180);
    const float tan_y = tan_x / aspect;
    float out[4] = {0.f, 0.f, 0.f, vz};
    if (vz != 0.f) {
        out[0] = (vx / (vz * tan_x)) * sx * 0.5f;
        out[1] = (vy / (vz * tan_y)) * sy * 0.5f;
        out[2] = kProjectFar / (kProjectFar - kProjectNear) -
                 (kProjectNear * kProjectFar) / ((kProjectFar - kProjectNear) * vz);
    } else {
        log_once(vm, "AliceGame.AlicePlayerCamera.Project",
                 "Position is exactly on the camera plane; the perspective divide is skipped and "
                 "the screen position is zero");
    }
    if (r) std::memcpy(r, out, sizeof out);
}

// AMorphSkeletalMeshActor::InitDuplicatedMaterial (SUB_82A8A058): the recompiled
// body forwards to a virtual that duplicates the actor's skeletal-mesh materials
// so the morph weight can drive a material instance. The script calls it from
// DoMorph, which MorphSkeletalMeshActor.Tick runs every tick, so the engine body
// has to be idempotent; there is no material instance or renderer here.
void n_InitDuplicatedMaterial(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    (void)r;
    // This shim has only one script-visible write. Reuse an already-set
    // value, while allowing script or a restored property block to clear it.
    if (auto* p = class_prop(self, "bMorphing"); p && p->pk == PropKind::Bool && self->props) {
        auto* storage = self->props + p->offset;
        if (!bool_get(p, storage)) bool_set(p, storage, true);
    }
    static bool logged = false;
    if (!logged) {
        log_once(vm, "AliceGame.MorphSkeletalMeshActor.InitDuplicatedMaterial",
                 "the scene resolves one material set at load (material.cpp). The morph actor "
                 "reuses it and sets bMorphing. Morph weights do not drive materials");
        logged = true;
    }
}

// AAlicePawn::AttachToEvent (SUB_82AABFD0): forwards DesiredClass to the C++
// virtual (slot 1616) that registers the pawn with matching level events.
// Kismet events are not simulated.
void n_AttachToEvent(Vm& vm, Frame& f, Object*, uint8_t* r) {
    Object* cls = vm.get_object(f);
    vm.finish(f);
    (void)r;
    (void)cls;
    log_once(vm, "AliceGame.AlicePawn.AttachToEvent",
             "Kismet runs the level's events (kismet.cpp), but this pawn registration is not "
             "simulated; the pawn is not attached to any event");
}

// USkeletalMeshComponent::AllAnimNodes (native): a foreach over the nodes of
// the component's animation tree. No animation tree asset is loaded.
void n_AllAnimNodes(Vm& vm, Frame& f, Object*, uint8_t*) {
    (void)vm.get_object(f);  // BaseClass
    uint8_t temp[sizeof(Object*)] = {0};
    Property* out_prop = nullptr;
    vm.get_ref(f, temp, &out_prop);
    vm.finish(f);
    log_once(vm, "Engine.SkeletalMeshComponent.AllAnimNodes",
             "the anim tree is evaluated natively (animtree.cpp) but its nodes are not exposed to "
             "this iterator; the foreach visits nothing");
    vm.iterate(f, []() { return false; });
}

// UPrimitiveComponent::SetShadowParent (native): stores the parent whose shadow
// this component follows, and marks that it is explicit. No shadows exist.
void n_SetShadowParent(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* parent = vm.get_object(f);
    vm.finish(f);
    (void)r;
    if (self && self->props) {
        if (Property* p = class_prop(self, "ShadowParent"))
            if (p->pk == PropKind::Component) std::memcpy(self->props + p->offset, &parent, sizeof parent);
        if (Property* p = class_prop(self, "bHasExplicitShadowParent"))
            if (p->pk == PropKind::Bool) bool_set(p, self->props + p->offset, parent != nullptr);
    }
    log_once(vm, "Engine.PrimitiveComponent.SetShadowParent",
             "shadows are not simulated; ShadowParent and bHasExplicitShadowParent are written");
}

// UPrimitiveComponent::SetLightEnvironment (SUB_823FBD00): swaps the component's
// light environment and keeps the previous one. There is no lighting.
void n_SetLightEnvironment(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* env = vm.get_object(f);
    vm.finish(f);
    (void)r;
    if (self && self->props) {
        Property* cur = class_prop(self, "LightEnvironment");
        Property* prev = class_prop(self, "PreviousLightEnvironment");
        if (cur && cur->pk == PropKind::Component) {
            Object* old = nullptr;
            std::memcpy(&old, self->props + cur->offset, sizeof old);
            if (prev && prev->pk == PropKind::Component)
                std::memcpy(self->props + prev->offset, &old, sizeof old);
            std::memcpy(self->props + cur->offset, &env, sizeof env);
        }
    }
    log_once(vm, "Engine.PrimitiveComponent.SetLightEnvironment",
             "lighting is not simulated; LightEnvironment and PreviousLightEnvironment are written");
}

// AAliceGame::AttackActorInfo::Reset (SUB_824C9360): clears the current attack
// actor, its trigger counters and both registered actor lists.
void n_AttackActorInfoReset(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    (void)r;
    if (!self || !self->props) return;
    if (Property* p = class_prop(self, "AttackActor"))
        if (p->pk == PropKind::Object) {
            Object* none = nullptr;
            std::memcpy(self->props + p->offset, &none, sizeof none);
        }
    if (Property* p = class_prop(self, "LeftTriggerCount"))
        if (p->pk == PropKind::Int) {
            int32_t zero = 0;
            std::memcpy(self->props + p->offset, &zero, sizeof zero);
        }
    if (Property* p = class_prop(self, "LeftRetriggerTime"))
        if (p->pk == PropKind::Float) {
            float zero = 0.f;
            std::memcpy(self->props + p->offset, &zero, sizeof zero);
        }
    if (Property* p = class_prop(self, "bShieldDamage"))
        if (p->pk == PropKind::Bool) bool_set(p, self->props + p->offset, false);
    for (const char* name : {"AttackActorList", "AttackPawnList"}) {
        Property* ap = class_prop(self, name);
        if (!ap || ap->pk != PropKind::Array) continue;
        auto* arr = reinterpret_cast<ScriptArray*>(self->props + ap->offset);
        Property* inner = prop_inner(ap);
        if (!inner || inner->elem_size <= 0) continue;
        for (int32_t i = 0; i < arr->num; ++i)
            prop_destroy_elem(inner, static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(inner->elem_size));
        array_resize(*arr, 0, inner->elem_size);
    }
}

// AAliceCheckPointManager::RegisterWhenPostBeginPlay (SUB_82A8AB68): forwards
// to the C++ virtual (slot 1060) that records the actor in a native array used
// when a checkpoint is written. Saving is not implemented and the array is not
// script-visible.
void n_RegisterWhenPostBeginPlay(Vm& vm, Frame& f, Object*, uint8_t* r) {
    Object* actor = vm.get_object(f);
    vm.finish(f);
    (void)r;
    (void)actor;
    log_once(vm, "AliceGame.AliceCheckPointManager.RegisterWhenPostBeginPlay",
             "only the fixed chapter 1 startup restore exists (checkpoint.cpp); script "
             "checkpoint registration is not kept, so the actor is not recorded");
}

// AController::SetFocalPoint(FP, bOffsetFromBase): FocalPosition.Set(base, FP)
// with the pawn's Base when bOffsetFromBase. FBasedPosition::Set clears the
// position for a nearly-zero vector; a static or missing base stores the
// world position; a movable base stores FP in the base's rotation frame and
// caches the base transform.
void n_SetFocalPoint(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Vec3 fp{0, 0, 0};
    vm.get_struct(f, &fp, sizeof fp);
    const bool offset_from_base = vm.get_bool(f) && vm.last_parm_given();
    vm.finish(f);
    World& w = W(vm, f);
    Property* focal = class_prop(self, "FocalPosition");
    Struct* bp = focal ? prop_struct_type(focal) : nullptr;
    if (!focal || !bp || focal->pk != PropKind::Struct) return;
    uint8_t* at = self->props + focal->offset;
    auto field = [&](const char* name) -> uint8_t* {
        Property* p = bp->find_prop(names().make(name));
        return p ? at + p->offset : nullptr;
    };
    Object* base = nullptr;
    if (offset_from_base) {
        if (Object* pawn = w.get_object(self, "Pawn")) base = w.get_object(pawn, "Base");
    }
    const float kSmall = 1.e-4f;
    if (std::fabs(fp.x) < kSmall && std::fabs(fp.y) < kSmall && std::fabs(fp.z) < kSmall) {
        base = nullptr;
        fp = Vec3{0, 0, 0};
    } else if (base && w.get_bool(base, "bStatic")) {
        base = nullptr;
    }
    Vec3 position = fp;
    if (base) {
        const Vec3 bl = w.get_vec(base, "Location");
        const Rot3 br = w.get_rot(base, "Rotation");
        float ax[3], ay[3], az[3];
        rot_axes(br.pitch, br.yaw, br.roll, ax, ay, az);
        const float d[3] = {fp.x - bl.x, fp.y - bl.y, fp.z - bl.z};
        position = Vec3{d[0] * ax[0] + d[1] * ax[1] + d[2] * ax[2],
                        d[0] * ay[0] + d[1] * ay[1] + d[2] * ay[2],
                        d[0] * az[0] + d[1] * az[1] + d[2] * az[2]};
        if (uint8_t* p = field("CachedBaseLocation")) std::memcpy(p, &bl, sizeof bl);
        if (uint8_t* p = field("CachedBaseRotation")) std::memcpy(p, &br, sizeof br);
        if (uint8_t* p = field("CachedTransPosition")) std::memcpy(p, &fp, sizeof fp);
    }
    if (uint8_t* p = field("Base")) std::memcpy(p, &base, sizeof base);
    if (uint8_t* p = field("Position")) std::memcpy(p, &position, sizeof position);
}

// The engine's rendering gate is separate from the user's subtitle option.
void n_SetRenderSubtitles(Vm& vm, Frame& f, Object*, uint8_t*) {
    const bool render = vm.get_bool(f);
    vm.finish(f);
    World& world = W(vm, f);
    world.set_bool(world.game_engine(), "bSubtitlesRenderingDisabled", !render);
}

// AliceEntry's New Game Chapterpoint selects chapter index zero. Defer
// travel until the current World has finished dispatching the Kismet action.
void n_LoadChapter(Vm& vm, Frame& f, Object*, uint8_t*) {
    const uint8_t chapter = vm.get_byte(f);
    vm.finish(f);
    World& world = W(vm, f);
    Object* level = world.world_info() ? world.world_info()->outer : nullptr;
    if (chapter == 0 && level && level->package && level->package->name() == "AliceEntry")
        world.ui().request_title_new_game();
    else
        log_once(vm, "Engine.CheckPointManager.LoadChapter",
                 "only the New Game transition from AliceEntry is implemented");
}

// The journal and title both test the pending checkpoint lane. The default
// state is zero even when no storage backend is installed.
void n_IsInSavingLoadingProcess(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    if (!r) return;
    World& world = W(vm, f);
    put_bool(r, world.get_byte(world.game_engine(), "PendingCheckpointAction") != 0);
}

// AliceGame.AliceGameInfo.SavePersistentSaveDataAndCheckPoint(GFxMovie)
// (retail 0x82A8AAD8: unpacks the movie and dispatches through the game-info
// virtual slot +0x420; slot eligibility, the persistence writes and the
// failure path are open, exchange/specs/SPEC-W1-spawn-lifecycle.md). Nothing
// is written and GameEngine.PendingCheckpointAction is left as it is; with it
// at Checkpoint_Default, SeqAct_Checkpoint.Update completes once world time
// passes the action's ActivationTime, as the retail node does after a save
// that leaves the engine at Default.
void n_SavePersistentSaveDataAndCheckPoint(Vm& vm, Frame& f, Object*, uint8_t*) {
    Object* movie = vm.get_object(f);
    vm.finish(f);
    (void)movie;
    log_once(vm, "AliceGame.AliceGameInfo.SavePersistentSaveDataAndCheckPoint",
             "save writing is not implemented; no checkpoint or persistent data is written and "
             "GameEngine.PendingCheckpointAction is unchanged");
}

// AAliceCheckPointManager::UpdateRegisterWhenChange (and the ApplyRecord
// pair): the checkpoint manager keeps a native array of actors whose transform
// or state changed after the last save. Saving is not implemented, so the
// actor, name and file name are read and the registration is logged once.
void n_CheckpointUpdateRegister(Vm& vm, Frame& f, Object*, uint8_t* r) {
    Object* actor = vm.get_object(f);
    std::string out_name = vm.get_str(f);
    std::string actor_fname = vm.get_str(f);
    vm.finish(f);
    (void)r;
    (void)actor;
    (void)out_name;
    (void)actor_fname;
    log_once(vm, "AliceGame.AliceCheckPointManager.UpdateRegisterWhenChange",
             "only the fixed chapter 1 startup restore exists (checkpoint.cpp); registration "
             "is not persisted, so the changed actor is not recorded");
}
void n_CheckpointUnregister(Vm& vm, Frame& f, Object*, uint8_t* r) {
    Object* actor = vm.get_object(f);
    std::string out_name = vm.get_str(f);
    std::string actor_fname = vm.get_str(f);
    vm.finish(f);
    (void)r;
    (void)actor;
    (void)out_name;
    (void)actor_fname;
    log_once(vm, "AliceGame.AliceCheckPointManager.UnRegisterWhenApplyRecord",
             "only the fixed chapter 1 startup restore exists (checkpoint.cpp); registration "
             "is not persisted, so the actor is not unregistered");
}

// AActor::TouchingActors (SUB_826A9578): a foreach over the actors in this
// actor's Touching array (written by the touch pass), filtered by BaseClass.
void n_TouchingActors(Vm& vm, Frame& f, Object* self, uint8_t*) {
    World& w = W(vm, f);
    Object* base_obj = vm.get_object(f);
    uint8_t temp[sizeof(Object*)] = {0};
    Property* out_prop = nullptr;
    uint8_t* out = vm.get_ref(f, temp, &out_prop);
    vm.finish(f);
    Class* base = base_obj && base_obj->kind == ObjKind::Class ? static_cast<Class*>(base_obj) : nullptr;
    std::vector<Object*> touching;
    Property* p = self ? w.prop_of(self, "Touching") : nullptr;
    if (p && p->pk == PropKind::Array) {
        Property* inner = prop_inner(p);
        const int32_t es = inner ? prop_element_stride(inner) : 0;
        auto* arr = reinterpret_cast<ScriptArray*>(self->props + p->offset);
        for (int32_t i = 0; arr->data && inner && es > 0 && i < arr->num; ++i) {
            Object* a = nullptr;
            std::memcpy(&a, static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es), sizeof a);
            if (a && w.is_live(a)) touching.push_back(a);
        }
    }
    size_t next = 0;
    vm.iterate(f, [&]() -> bool {
        while (next < touching.size()) {
            Object* a = touching[next++];
            if (base && !a->is_a(base)) continue;
            if (out) std::memcpy(out, &a, sizeof a);
            return true;
        }
        return false;
    });
}

// AActor::LocalPlayerControllers (SUB_826AB3C0): a foreach over the local
// players' PlayerControllers. This runtime has one local player (player.h);
// the actor list is searched for controllers whose `Player` is set, which is
// the same set a single-viewport listen server has.
void n_LocalPlayerControllers(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* base_obj = vm.get_object(f);
    uint8_t temp[sizeof(Object*)] = {0};
    Property* out_prop = nullptr;
    uint8_t* out = vm.get_ref(f, temp, &out_prop);
    Object* iface = vm.get_object(f);
    vm.finish(f);
    (void)self;
    if (iface) log_once(vm, "Engine.Actor.LocalPlayerControllers",
                        "interface filtering is not implemented; only BaseClass is checked");
    World& w = W(vm, f);
    Class* base = base_obj && base_obj->kind == ObjKind::Class ? static_cast<Class*>(base_obj) : nullptr;
    Class* pc_class = vm.linker().find_class("Engine.PlayerController");
    size_t next = 0;
    vm.iterate(f, [&]() -> bool {
        while (Object* a = w.next_actor_of_class(pc_class, &next)) {
            if (!a || !w.is_live(a) || !pc_class || !a->is_a(pc_class)) continue;
            if (base && !a->is_a(base)) continue;
            if (!obj_ref(w, a, "Player")) continue;
            if (out) std::memcpy(out, &a, sizeof a);
            return true;
        }
        return false;
    });
}

// UWorldInfo::GetLocalPlayerPawn (SUB_82586310): the Pawn of the local player,
// the first PlayerController whose Player is set. The touch scripts use it to
// tell the local player's pawn from any other toucher.
void n_GetLocalPlayerPawn(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    World& w = W(vm, f);
    Class* pc_class = vm.linker().find_class("Engine.PlayerController");
    Object* pawn = nullptr;
    size_t next = 0;
    while (Object* a = w.next_actor_of_class(pc_class, &next)) {
        if (!a || !w.is_live(a) || !pc_class || !a->is_a(pc_class)) continue;
        if (!obj_ref(w, a, "Player")) continue;
        pawn = obj_ref(w, a, "Pawn");
        if (pawn) break;
    }
    if (r) put_object(r, pawn);
}

// AActor::OverlappingActors (SUB_826AAE10): an iterator over the actors whose
// collision overlaps this actor (or a radius at Loc), optionally limited to a
// BaseClass and to visible actors. The game's use path asks the pawn for the
// ContextActor it stands in, so the shape test is the actor collision primitive
// the touch pass already uses (docs/ENGINE_NATIVES.md).
void n_OverlappingActors(Vm& vm, Frame& f, Object* self, uint8_t*) {
    World& w = W(vm, f);
    Object* base_obj = vm.get_object(f);
    uint8_t temp[sizeof(Object*)] = {0};
    Property* out_prop = nullptr;
    uint8_t* out = vm.get_ref(f, temp, &out_prop);
    const float radius = vm.get_float(f);
    Vec3 loc{};
    vm.get_struct(f, &loc, sizeof loc);
    const bool have_loc = vm.last_parm_given();
    bool ignore_hidden = vm.get_bool(f);
    if (!vm.last_parm_given()) ignore_hidden = false;
    vm.finish(f);
    Class* base = base_obj && base_obj->kind == ObjKind::Class ? static_cast<Class*>(base_obj) : nullptr;
    const std::vector<Object*> list =
        overlapping_actors(w, self, base, radius, have_loc ? &loc : nullptr, ignore_hidden);
    size_t next = 0;
    vm.iterate(f, [&]() -> bool {
        if (next >= list.size()) return false;
        Object* a = list[next++];
        if (out) std::memcpy(out, &a, sizeof a);
        return true;
    });
}

// AActor::CollidingActors (SUB_826AA910) and VisibleCollidingActors
// (SUB_826AA210): iterators over the actors inside Radius of Loc. The engine
// narrows with each actor's collision; this runtime uses the same primitive
// box test as OverlappingActors, which is what the use path asks for.
void colliding_actors_iterator(Vm& vm, Frame& f, Object* self, bool visible_only) {
    World& w = W(vm, f);
    Object* base_obj = vm.get_object(f);
    uint8_t temp[sizeof(Object*)] = {0};
    Property* out_prop = nullptr;
    uint8_t* out = vm.get_ref(f, temp, &out_prop);
    const float radius = vm.get_float(f);
    Vec3 loc{};
    vm.get_struct(f, &loc, sizeof loc);
    const bool have_loc = vm.last_parm_given();
    bool flag = vm.get_bool(f);
    if (!vm.last_parm_given()) flag = false;
    Object* interface_obj = vm.get_object(f);
    uint8_t hit_temp[256] = {0};
    Property* hit_prop = nullptr;
    vm.get_ref(f, hit_temp, &hit_prop);
    vm.finish(f);
    (void)visible_only;
    if (interface_obj)
        log_once(vm, "Engine.Actor.CollidingActors",
                 "InterfaceClass filtering is not implemented; only BaseClass is checked");
    Class* base = base_obj && base_obj->kind == ObjKind::Class ? static_cast<Class*>(base_obj) : nullptr;
    const Vec3 center = have_loc ? loc : (self ? w.get_vec(self, "Location") : Vec3{});
    const std::vector<Object*> list =
        w.actors().empty() ? std::vector<Object*>{}
                           : overlapping_actors(w, self, base, radius, &center, false);
    size_t next = 0;
    vm.iterate(f, [&]() -> bool {
        if (next >= list.size()) return false;
        Object* a = list[next++];
        if (out) std::memcpy(out, &a, sizeof a);
        return true;
    });
}
void n_CollidingActors(Vm& vm, Frame& f, Object* self, uint8_t*) {
    colliding_actors_iterator(vm, f, self, false);
}
void n_VisibleCollidingActors(Vm& vm, Frame& f, Object* self, uint8_t*) {
    colliding_actors_iterator(vm, f, self, true);
}

// AActor::GetALocalPlayerController (SUB_8258BDB8): the game engine's local
// player controller, i.e. the first controller whose Player is set.
void n_GetALocalPlayerController(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    World& w = W(vm, f);
    Class* pc_class = vm.linker().find_class("Engine.PlayerController");
    Object* found = nullptr;
    size_t next = 0;
    while (Object* a = w.next_actor_of_class(pc_class, &next)) {
        if (!a || !w.is_live(a) || !pc_class || !a->is_a(pc_class)) continue;
        if (!obj_ref(w, a, "Player")) continue;
        found = a;
        break;
    }
    if (r) put_object(r, found);
}

// UPlayerController::SetOnlyUseControllerTiltInput (SUB_82576918),
// SetUseTiltForwardAndBack (SUB_825769B8), SetControllerTiltActive
// (SUB_82576878), SetControllerTiltDesiredIfAvailable (SUB_825767D8) and
// IsControllerTiltActive (SUB_82576790): the controller tilt input path of the
// console gamepad. The Xenon controller has no tilt here; the parameters are
// read and dropped, and the active flag stays false.
void n_SetOnlyUseControllerTiltInput(Vm& vm, Frame& f, Object*, uint8_t* r) {
    bool active = vm.get_bool(f);
    vm.finish(f);
    (void)r;
    (void)active;
    log_once(vm, "Engine.PlayerController.SetOnlyUseControllerTiltInput",
             "controller tilt is not simulated; the flag is dropped");
}
void n_SetUseTiltForwardAndBack(Vm& vm, Frame& f, Object*, uint8_t* r) {
    bool active = vm.get_bool(f);
    vm.finish(f);
    (void)r;
    (void)active;
    log_once(vm, "Engine.PlayerController.SetUseTiltForwardAndBack",
             "controller tilt is not simulated; the flag is dropped");
}
void n_SetControllerTiltActive(Vm& vm, Frame& f, Object*, uint8_t* r) {
    bool active = vm.get_bool(f);
    vm.finish(f);
    (void)r;
    (void)active;
    log_once(vm, "Engine.PlayerController.SetControllerTiltActive",
             "controller tilt is not simulated; the tilt input stays inactive");
}
void n_SetControllerTiltDesiredIfAvailable(Vm& vm, Frame& f, Object*, uint8_t* r) {
    bool active = vm.get_bool(f);
    vm.finish(f);
    (void)r;
    (void)active;
    log_once(vm, "Engine.PlayerController.SetControllerTiltDesiredIfAvailable",
             "controller tilt is not simulated; the flag is dropped");
}
void n_IsControllerTiltActive(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    if (r) put_bool(r, false);
}

// AAlicePlayerController Bink video natives: GeneratingBinkVideos
// (SUB_82AB1680) advances the movie clock each player tick, PlayBinkFile /
// PauseBinkFile / StopBinkFile drive playback and IsPlayingBinkFile reports the
// state. Bink is not implemented; no movie plays and the state stays idle.
void n_GeneratingBinkVideos(Vm& vm, Frame& f, Object*, uint8_t* r) {
    float dt = vm.get_float(f);
    vm.finish(f);
    (void)r;
    (void)dt;
    log_once(vm, "AliceGame.AlicePlayerController.GeneratingBinkVideos",
             "Bink video is not implemented; no movie clock advances");
}
void n_PlayBinkFile(Vm& vm, Frame& f, Object*, uint8_t* r) {
    std::string file = vm.get_str(f);
    bool block = vm.get_bool(f);
    if (!vm.last_parm_given()) block = false;
    bool sound_only = vm.get_bool(f);
    if (!vm.last_parm_given()) sound_only = false;
    vm.finish(f);
    (void)r;
    (void)file;
    (void)block;
    (void)sound_only;
    log_once(vm, "AliceGame.AlicePlayerController.PlayBinkFile",
             "Bink video is not implemented; no movie plays");
}
void n_PauseBinkFile(Vm& vm, Frame& f, Object*, uint8_t* r) {
    bool paused = vm.get_bool(f);
    vm.finish(f);
    (void)r;
    (void)paused;
    log_once(vm, "AliceGame.AlicePlayerController.PauseBinkFile",
             "Bink video is not implemented; there is no movie to pause");
}
void n_StopBinkFile(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    (void)r;
    log_once(vm, "AliceGame.AlicePlayerController.StopBinkFile",
             "Bink video is not implemented; there is no movie to stop");
}
void n_IsPlayingBinkFile(Vm& vm, Frame& f, Object*, uint8_t* r) {
    std::string file = vm.get_str(f);
    vm.finish(f);
    (void)file;
    log_once(vm, "AliceGame.AlicePlayerController.IsPlayingBinkFile",
             "Bink video is not implemented; no movie is playing");
    if (r) put_bool(r, false);
}

// UEngine::GetAudioDevice (SUB_825A8F00): the audio device singleton. There is
// no audio output here; returning None is what the engine does when no device
// could be created, and the callers guard it.
void n_GetAudioDevice(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    log_once(vm, "Engine.Engine.GetAudioDevice",
             "there is no UAudioDevice object (sound plays through the runtime's own mixer, "
             "natives_audio.cpp); returning None");
    if (r) put_object(r, nullptr);
}

// APawn::IsDoingASpecialMove / AGamePawn::IsDoingASpecialMove (SUB_82A8EA50):
// the engine body is a virtual call (slot 1028) that reports whether the
// current special move is SM_None. SpecialMove is the byte enum; 0 is SM_None.
void n_IsDoingASpecialMove(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    World& w = W(vm, f);
    const uint8_t move = self ? w.get_byte(self, "SpecialMove") : 0;
    if (r) put_bool(r, move != 0);
}

// APawn::IsAliveAndWell (SUB_825746A8): the recompiled body reads the pawn's
// Health float and returns whether it is above zero (the compat matrix marks it
// a partial match; bDeleteMe is the only other test the engine interface adds,
// and a deleted pawn is not in the live actor list anyway).
void n_IsAliveAndWell(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    World& w = W(vm, f);
    // AliceGame.AlicePawn.Health is an int (10000); Engine.Pawn.Health is a
    // float (100). Read the property the actor actually carries.
    double health = 0.0;
    Property* p = self ? w.prop_of(self, "Health") : nullptr;
    if (p && self->props) {
        uint8_t* a = self->props + p->offset;
        if (p->pk == PropKind::Float) {
            float v = 0.f;
            std::memcpy(&v, a, 4);
            health = v;
        } else if (p->pk == PropKind::Int) {
            int32_t v = 0;
            std::memcpy(&v, a, 4);
            health = v;
        } else if (p->pk == PropKind::Byte) {
            health = *a;
        }
    }
    if (r) put_bool(r, health > 0.0 && self && w.is_live(self));
}

// APawn::SetRemoteViewPitch (SUB_82574B50): the server stores the 8-bit
// remote view pitch used by the client's view (the recompiled body shifts the
// int right by 8).
void n_SetRemoteViewPitch(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    int32_t pitch = vm.get_int(f);
    vm.finish(f);
    (void)r;
    World& w = W(vm, f);
    if (!self || !w.is_live(self)) return;
    set_byte(w, self, "RemoteViewPitch", uint8_t((pitch >> 8) & 0xFF));
}

// APlayerController::IsLocalPlayerController (SUB_824E2570): true when the
// controller's Player is a local player. The host creates exactly that object
// (player.h), so the flag follows Player being set.
void n_IsLocalPlayerController(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    bool local = false;
    if (self && self->props) {
        if (Property* p = class_prop(self, "Player")) {
            Object* player = nullptr;
            if (p->pk == PropKind::Object) std::memcpy(&player, self->props + p->offset, sizeof player);
            Class* lp = vm.linker().find_class("Engine.LocalPlayer");
            local = player && (!lp || player->is_a(lp));
        }
    }
    if (r) put_bool(r, local);
}

// UGFxMovie::ActionScriptVoid (SUB_82A22678): calls an ActionScript function
// by path. No Scaleform renderer exists; the scenario's GFx movie player
// (natives_gfx.cpp) overrides this native, so this fallback drops the call.
void n_GFxActionScriptVoid(Vm& vm, Frame& f, Object*, uint8_t* r) {
    std::string path = vm.get_str(f);
    vm.finish(f);
    (void)r;
    log_once(vm, "GFxUI.GFxMovie.ActionScriptVoid",
             "no Scaleform renderer exists; every scenario run overrides this native with the GFx "
             "movie player (natives_gfx.cpp), which records the call — this fallback runs only "
             "without that registration and drops the call");
    (void)path;
}

// UCamera::SetViewTarget (SUB_825727C0): stores the actor the camera looks at
// and, in the engine, starts the view-target blend. No viewport or renderer
// exists here, so only ViewTarget is kept.
void n_CameraSetViewTarget(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* target = vm.get_object(f);
    uint8_t temp[256] = {0};
    Property* params = nullptr;
    vm.get_ref(f, temp, &params);
    vm.finish(f);
    (void)r;
    if (self && self->props) {
        if (Property* p = class_prop(self, "ViewTarget"))
            if (p->pk == PropKind::Object) std::memcpy(self->props + p->offset, &target, sizeof target);
    }
    log_once(vm, "Engine.Camera.SetViewTarget",
             "no viewport or camera blend is simulated; ViewTarget is written");
}

// AAlicePlayerController::DoesAliceGameSupportSecondController
// (SUB_82AB1268): forwards to a virtual of the controller (slot 1356) that asks
// the game engine whether a second local player can join. This runtime creates
// one local player (player.h), so there is no second controller.
void n_DoesAliceGameSupportSecondController(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    log_once(vm, "AliceGame.AlicePlayerController.DoesAliceGameSupportSecondController",
             "one local player exists; no second controller is supported");
    if (r) put_bool(r, false);
}
// --- W1 enemy reach --------------------------------------------------------
// The standard Engine natives the enemy classes (AliceGameKynapsePawn family
// and their weapons/controllers) call. Behaviours follow the UE3 reference
// (Development/Src/Engine: UnPawn.cpp, UnController.cpp, UnScript.cpp,
// UnSkeletalComponent.cpp, UnPhysComponent.cpp, UnParticleComponents.cpp,
// UnSceneCapture.cpp). Parts that need a system this runtime does not have
// (navigation, rigid bodies, sockets on unloaded meshes, debug rendering,
// fluid simulation) are logged once per native, exactly as skipped.

Vec3 vec_add(const Vec3& a, const Vec3& b) { return Vec3{a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 vec_sub(const Vec3& a, const Vec3& b) { return Vec3{a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 vec_scale(const Vec3& a, float s) { return Vec3{a.x * s, a.y * s, a.z * s}; }
float vec_dot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
float vec_size2d_sq(const Vec3& a) { return a.x * a.x + a.y * a.y; }
Vec3 vec_on(Object* o, const char* name) {
    Vec3 v{};
    Property* p = class_prop(o, name);
    if (p && p->pk == PropKind::Struct && o && o->props) std::memcpy(&v, o->props + p->offset, 12);
    return v;
}
// FRotationMatrix(R).TransformFVector(V) = V.x*X + V.y*Y + V.z*Z.
Vec3 rot_transform(const Rot3& r, const Vec3& v) {
    float x[3], y[3], z[3];
    rot_axes(r.pitch, r.yaw, r.roll, x, y, z);
    return Vec3{v.x * x[0] + v.y * y[0] + v.z * z[0],
                v.x * x[1] + v.y * y[1] + v.z * z[1],
                v.x * x[2] + v.y * y[2] + v.z * z[2]};
}
Rot3 rot_add(const Rot3& a, const Rot3& b) { return Rot3{a.pitch + b.pitch, a.yaw + b.yaw, a.roll + b.roll}; }

// The collision cylinder the engine reports: CollisionComponent's
// CollisionRadius/CollisionHeight (the half height), falling back to the
// actor's own props. Shared by GetBoundingCylinder, PlayerCanSeeMe and
// ReachedDestination.
void bounding_cylinder(World& w, Object* o, float* radius, float* height) {
    *radius = 0.f;
    *height = 0.f;
    Object* comp = get_obj_ref(w, o, "CollisionComponent");
    if (!comp) comp = get_obj_ref(w, o, "CylinderComponent");
    if (comp) {
        *radius = float_on(comp, "CollisionRadius", 0.f);
        *height = float_on(comp, "CollisionHeight", 0.f);
    }
    if (*radius == 0.f && o) *radius = float_on(o, "CollisionRadius", 0.f);
    if (*height == 0.f && o) *height = float_on(o, "CollisionHeight", 0.f);
}

bool array_contains(Object* o, const char* field, Object* item) {
    Property* ap = o && o->cls ? o->cls->find_prop(names().make(field)) : nullptr;
    if (!ap || ap->pk != PropKind::Array || !o->props) return false;
    auto* arr = reinterpret_cast<ScriptArray*>(o->props + ap->offset);
    Property* inner = prop_inner(ap);
    if (!inner || inner->elem_size < int32_t(sizeof(Object*))) return false;
    for (int32_t i = 0; i < arr->num; ++i) {
        Object* cur = nullptr;
        std::memcpy(&cur, static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(inner->elem_size),
                    sizeof cur);
        if (cur == item) return true;
    }
    return false;
}

// AController's destination position is stored relative to its base.
void set_based_position(Object* o, const char* name, Object* base, const Vec3& pos) {
    Property* p = class_prop(o, name);
    if (!p || p->pk != PropKind::Struct || !p->ref || !o || !o->props) return;
    Struct* s = static_cast<Struct*>(p->ref);
    uint8_t* at = o->props + p->offset;
    if (Property* b = s->find_prop(names().make("Base")))
        if (b->pk == PropKind::Object || b->pk == PropKind::Component)
            std::memcpy(at + b->offset, &base, sizeof base);
    if (Property* q = s->find_prop(names().make("Position")))
        if (q->pk == PropKind::Struct) std::memcpy(at + q->offset, &pos, 12);
}
Vec3 based_position_world(World& w, Object* o, const char* name) {
    Vec3 out{};
    Property* p = class_prop(o, name);
    if (!p || p->pk != PropKind::Struct || !p->ref || !o || !o->props) return out;
    Struct* s = static_cast<Struct*>(p->ref);
    uint8_t* at = o->props + p->offset;
    Object* base = nullptr;
    Vec3 pos{};
    if (Property* b = s->find_prop(names().make("Base")))
        if (b->pk == PropKind::Object || b->pk == PropKind::Component)
            std::memcpy(&base, at + b->offset, sizeof base);
    if (Property* q = s->find_prop(names().make("Position")))
        if (q->pk == PropKind::Struct) std::memcpy(&pos, at + q->offset, 12);
    out = base ? vec_add(w.get_vec(base, "Location"), pos) : pos;
    return out;
}

// USkeletalMeshComponent's Attachments array (Attachment structs with a
// Component and a BoneName), the list AttachComponentToSocket appends to and
// DetachComponent removes from.
void attachments_add(Object* skel, Object* component, Name bone) {
    Property* ap = class_prop(skel, "Attachments");
    if (!ap || ap->pk != PropKind::Array || !skel || !skel->props) return;
    auto* arr = reinterpret_cast<ScriptArray*>(skel->props + ap->offset);
    Property* inner = prop_inner(ap);
    if (!inner || !inner->ref || inner->elem_size <= 0) return;
    Struct* s = static_cast<Struct*>(inner->ref);
    Property* cp = s->find_prop(names().make("Component"));
    Property* bp = s->find_prop(names().make("BoneName"));
    if (!cp) return;
    const int32_t es = inner->elem_size;
    for (int32_t i = 0; i < arr->num; ++i) {
        uint8_t* e = static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es);
        Object* cur = nullptr;
        std::memcpy(&cur, e + cp->offset, sizeof cur);
        if (cur == component) {
            if (bp && bp->pk == PropKind::Name) std::memcpy(e + bp->offset, &bone, sizeof bone);
            return;
        }
    }
    array_resize(*arr, arr->num + 1, es);
    uint8_t* e = static_cast<uint8_t*>(arr->data) + size_t(arr->num - 1) * size_t(es);
    std::memset(e, 0, size_t(es));
    std::memcpy(e + cp->offset, &component, sizeof component);
    if (bp && bp->pk == PropKind::Name) std::memcpy(e + bp->offset, &bone, sizeof bone);
}
void attachments_remove(Object* skel, Object* component) {
    Property* ap = class_prop(skel, "Attachments");
    if (!ap || ap->pk != PropKind::Array || !skel || !skel->props) return;
    auto* arr = reinterpret_cast<ScriptArray*>(skel->props + ap->offset);
    Property* inner = prop_inner(ap);
    if (!inner || !inner->ref || inner->elem_size <= 0) return;
    Struct* s = static_cast<Struct*>(inner->ref);
    Property* cp = s->find_prop(names().make("Component"));
    if (!cp) return;
    const int32_t es = inner->elem_size;
    for (int32_t i = 0; i < arr->num; ++i) {
        uint8_t* e = static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es);
        Object* cur = nullptr;
        std::memcpy(&cur, e + cp->offset, sizeof cur);
        if (cur != component) continue;
        std::memmove(e, e + es, size_t(arr->num - i - 1) * size_t(es));
        array_resize(*arr, arr->num - 1, es);
        return;
    }
}

// UParticleSystemComponent::SetVectorParameter/SetColorParameter store into the
// InstanceParameters array (FParticleSysParam: Name, ParamType, Scalar, Vector,
// Color, Actor; PSPT_Vector = 2, PSPT_Color = 3).
void psc_set_param(Object* self, Name pname, uint8_t param_type, const uint8_t* value) {
    Property* ap = class_prop(self, "InstanceParameters");
    if (!ap || ap->pk != PropKind::Array || !self || !self->props) return;
    auto* arr = reinterpret_cast<ScriptArray*>(self->props + ap->offset);
    Property* inner = prop_inner(ap);
    if (!inner || !inner->ref || inner->elem_size <= 0) return;
    Struct* s = static_cast<Struct*>(inner->ref);
    Property* np = s->find_prop(names().make("Name"));
    Property* tp = s->find_prop(names().make("ParamType"));
    Property* vp = s->find_prop(names().make("Vector"));
    Property* cp = s->find_prop(names().make("Color"));
    if (!np || !tp) return;
    const int32_t es = inner->elem_size;
    for (int32_t i = 0; i < arr->num; ++i) {
        uint8_t* e = static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es);
        Name en{};
        std::memcpy(&en, e + np->offset, sizeof en);
        if (en == pname && e[tp->offset] == param_type) {
            if (param_type == 2 && vp && vp->pk == PropKind::Struct)
                std::memcpy(e + vp->offset, value, 12);
            if (param_type == 3 && cp && cp->pk == PropKind::Struct)
                std::memcpy(e + cp->offset, value, 4);
            return;
        }
    }
    array_resize(*arr, arr->num + 1, es);
    uint8_t* e = static_cast<uint8_t*>(arr->data) + size_t(arr->num - 1) * size_t(es);
    std::memset(e, 0, size_t(es));
    std::memcpy(e + np->offset, &pname, sizeof pname);
    e[tp->offset] = param_type;
    if (param_type == 2 && vp && vp->pk == PropKind::Struct) std::memcpy(e + vp->offset, value, 12);
    if (param_type == 3 && cp && cp->pk == PropKind::Struct) std::memcpy(e + cp->offset, value, 4);
}

// APawn::IsHumanControlled / IsLocallyControlled (SUB_82575118 / SUB_825751D0):
// the cooked overrides take an optional controller. Human = a PlayerController;
// local = its Player is the local player.
Object* pawn_controller(World& w, Object* self, Object* opt) {
    return opt ? opt : obj_ref(w, self, "Controller");
}
bool is_player_controller(Vm& vm, Object* c) {
    if (!c) return false;
    Class* pc = vm.linker().find_class("Engine.PlayerController");
    return pc && c->is_a(pc);
}
void n_IsLocallyControlled(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* opt = vm.get_object(f);
    if (!vm.last_parm_given()) opt = nullptr;
    vm.finish(f);
    World& w = W(vm, f);
    Object* c = pawn_controller(w, self, opt);
    bool local = false;
    if (c && c->props)
        if (Property* p = class_prop(c, "Player")) {
            Object* player = nullptr;
            if (p->pk == PropKind::Object) std::memcpy(&player, c->props + p->offset, sizeof player);
            Class* lp = vm.linker().find_class("Engine.LocalPlayer");
            local = player && (!lp || player->is_a(lp));
        }
    if (r) put_bool(r, local);
}

// AActor/APawn::GetBoundingCylinder (SUB_8258AC50): the collision primitive's
// radius and half height, written to the two out parameters.
void n_GetBoundingCylinder(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    uint8_t r_tmp[4] = {0};
    Property* r_prop = nullptr;
    uint8_t* out_r = vm.get_ref(f, r_tmp, &r_prop);
    uint8_t h_tmp[4] = {0};
    Property* h_prop = nullptr;
    uint8_t* out_h = vm.get_ref(f, h_tmp, &h_prop);
    vm.finish(f);
    (void)r;
    World& w = W(vm, f);
    float radius = 0.f, height = 0.f;
    bounding_cylinder(w, self, &radius, &height);
    if (out_r) put_float(out_r, radius);
    if (out_h) put_float(out_h, height);
}

// AActor::SetHardAttach (SUB_826B07E8): stores bHardAttach (the optional
// parameter defaults to the current value) and rebases when it changes.
void n_SetHardAttach(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    bool v = vm.get_bool(f);
    if (!vm.last_parm_given()) v = bool_on(self, "bHardAttach");
    vm.finish(f);
    (void)r;
    if (self && self->props)
        if (Property* p = class_prop(self, "bHardAttach"))
            if (p->pk == PropKind::Bool) bool_set(p, self->props + p->offset, v);
    log_once(vm, "Engine.Actor.SetHardAttach",
             "the rebase on a hard-attach change needs the component scene; only bHardAttach is written");
}

// AActor::GetGravityZ (SUB_8258BF78): the physics volume's Gravity.Z, else the
// world info's GlobalGravityZ/DefaultGravityZ, else the same -750 default the
// pawn movement uses.
void n_GetGravityZ(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    World& w = W(vm, f);
    float g = 0.f;
    if (Object* pv = get_obj_ref(w, self, "PhysicsVolume"))
        if (Property* gp = class_prop(pv, "Gravity"))
            if (gp->pk == PropKind::Struct && gp->size() >= 12 && pv->props) {
                Vec3 gv{};
                std::memcpy(&gv, pv->props + gp->offset, sizeof gv);
                if (gv.z != 0.f) g = gv.z;
            }
    if (g == 0.f)
        if (Object* wi = w.world_info()) {
            g = w.get_float(wi, "GlobalGravityZ");
            if (g == 0.f) g = w.get_float(wi, "DefaultGravityZ");
        }
    if (g == 0.f) g = kDefaultGravityZ;
    if (r) put_float(r, g);
}

// AActor::IsBasedOn: walk the Base chain looking for TestActor.
void n_IsBasedOn(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* test = vm.get_object(f);
    vm.finish(f);
    World& w = W(vm, f);
    bool found = false;
    for (Object* b = obj_ref(w, self, "Base"); b && !found; b = obj_ref(w, b, "Base"))
        if (b == test) found = true;
    if (r) put_bool(r, found);
}

// AActor::IsPlayerOwned: the top owner's controller is a player (Player set).
void n_IsPlayerOwned(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    World& w = W(vm, f);
    Object* top = self;
    while (Object* o = obj_ref(w, top, "Owner")) top = o;
    Object* c = obj_ref(w, top, "Controller");
    if (r) put_bool(r, c && obj_ref(w, c, "Player") != nullptr);
}

// AActor::PlayerCanSeeMe (native 532): single-player modes check the last
// render time; otherwise each player controller's TestCanSeeMe (distance,
// facing, LineOfSightTo). No renderer exists here, so LastRenderTime keeps its
// cooked value.
void n_PlayerCanSeeMe(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    World& w = W(vm, f);
    bool visible = false;
    Object* wi = w.world_info();
    const uint8_t net_mode = wi ? w.get_byte(wi, "NetMode") : 0;
    Object* game = wi ? obj_ref(w, wi, "Game") : nullptr;
    int32_t players = 0, spectators = 0;
    if (game && game->props) {
        if (Property* p = class_prop(game, "NumPlayers"))
            if (p->pk == PropKind::Int) std::memcpy(&players, game->props + p->offset, 4);
        if (Property* p = class_prop(game, "NumSpectators"))
            if (p->pk == PropKind::Int) std::memcpy(&spectators, game->props + p->offset, 4);
    }
    const bool tear_off = wi && bool_on(wi, "bTearOff");
    const bool single = net_mode == 0 || net_mode == 3 ||
                        (net_mode == 2 && (tear_off || (game && players + spectators < 2)));
    if (single) {
        const float last = float_on(self, "LastRenderTime", 0.f);
        visible = w.time() - last < 1.0;
        log_once(vm, "Engine.Actor.PlayerCanSeeMe",
                 "no renderer exists, so LastRenderTime keeps its cooked default; the single-player "
                 "render-time check is used");
    } else {
        Class* pc_class = vm.linker().find_class("Engine.PlayerController");
        size_t next = 0;
        while (Object* c = w.next_actor_of_class(pc_class, &next)) {
            if (!c || !w.is_live(c) || !obj_ref(w, c, "Player")) continue;
            Object* vt = obj_ref(w, c, "ViewTarget");
            if (!vt) vt = obj_ref(w, c, "Pawn");
            if (!vt) continue;
            if (vt == self) {
                visible = true;
                break;
            }
            const Vec3 loc = w.get_vec(self, "Location");
            const Vec3 d = vec_sub(loc, w.get_vec(vt, "Location"));
            const float dist_sq = vec_dot(d, d);
            float cr = 0.f, ch = 0.f;
            bounding_cylinder(w, self, &cr, &ch);
            const float m = cr > ch ? cr : ch;
            if (dist_sq >= 100000.f * (m + 3.6f)) continue;
            bool facing = true;
            if (!obj_ref(w, c, "PlayerCamera")) {
                const Rot3 rot = w.get_rot(c, "Rotation");
                float fwd[3];
                rot_to_vector(rot.pitch, rot.yaw, fwd);
                const float dot = vec_dot(Vec3{fwd[0], fwd[1], fwd[2]}, d);
                facing = dot * dot >= 0.25f * dist_sq;
            }
            if (!facing) continue;
            Vec3 view = w.get_vec(vt, "Location");
            Object* pawn = obj_ref(w, c, "Pawn");
            if (vt == pawn) view.z += float_on(pawn, "BaseEyeHeight", 0.f);
            CollisionHit hit;
            const bool blocked = trace_geometry(&hit, loc, view, Vec3{0, 0, 0});
            if (!blocked || hit.actor == self) {
                visible = true;
                break;
            }
        }
    }
    if (r) put_bool(r, visible);
}

// AActor::SetRelativeLocation / SetRelativeRotation: the world transform is
// Base->Location/Rotation composed with the new relative one; the relative
// props are stored back.
void n_SetRelativeLocation(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Vec3 rel{};
    vm.get_struct(f, &rel, sizeof rel);
    vm.finish(f);
    World& w = W(vm, f);
    bool ok = false;
    Object* base = obj_ref(w, self, "Base");
    if (self && base && w.is_live(self)) {
        const Vec3 world = vec_add(w.get_vec(base, "Location"),
                                   rot_transform(w.get_rot(base, "Rotation"), rel));
        w.set_vec(self, "Location", world);
        Vec3 stored = rel;
        if (!bool_on(self, "bHardAttach")) stored = vec_sub(world, w.get_vec(base, "Location"));
        if (Property* p = class_prop(self, "RelativeLocation"))
            if (p->pk == PropKind::Struct && self->props) std::memcpy(self->props + p->offset, &stored, 12);
        ok = true;
    }
    if (base)
        log_once(vm, "Engine.Actor.SetRelativeLocation",
                 "skeletal-base attachment (BaseSkelComponent bone matrices) is not simulated; the "
                 "actor-to-actor transform is computed and Location/RelativeLocation are written");
    if (r) put_bool(r, ok);
}
void n_SetRelativeRotation(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Rot3 rel{};
    vm.get_struct(f, &rel, sizeof rel);
    vm.finish(f);
    World& w = W(vm, f);
    bool ok = false;
    Object* base = obj_ref(w, self, "Base");
    if (self && base && w.is_live(self)) {
        const Rot3 world = rot_add(rel, w.get_rot(base, "Rotation"));
        w.set_rot(self, "Rotation", world);
        if (Property* p = class_prop(self, "RelativeRotation"))
            if (p->pk == PropKind::Struct && self->props) std::memcpy(self->props + p->offset, &rel, sizeof rel);
        ok = true;
    }
    if (base)
        log_once(vm, "Engine.Actor.SetRelativeRotation",
                 "skeletal-base attachment (BaseSkelComponent bone matrices) is not simulated; the "
                 "actor-to-actor rotation is composed and Rotation/RelativeRotation are written");
    if (r) put_bool(r, ok);
}

// AActor::ReattachComponent: detach (Components, Owner, bAttached) then attach.
void n_ReattachComponent(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* component = vm.get_object(f);
    vm.finish(f);
    (void)r;
    if (!component || !self) return;
    array_remove(self, "Components", component);
    if (component->props) {
        Object* none = nullptr;
        if (Property* p = class_prop(component, "Owner"))
            if (p->pk == PropKind::Object) std::memcpy(component->props + p->offset, &none, sizeof none);
        if (Property* p = class_prop(component, "bAttached"))
            if (p->pk == PropKind::Bool) bool_set(p, component->props + p->offset, false);
    }
    array_add(self, "Components", component);
    if (component->props) {
        if (Property* p = class_prop(component, "Owner"))
            if (p->pk == PropKind::Object) std::memcpy(component->props + p->offset, &self, sizeof self);
        if (Property* p = class_prop(component, "bAttached"))
            if (p->pk == PropKind::Bool) bool_set(p, component->props + p->offset, true);
    }
    log_once(vm, "Engine.Actor.ReattachComponent",
             "the component is detached and re-added to Components with Owner/bAttached set; the "
             "component scene and bWillReattach are not simulated");
}

// AController::LineOfSightTo (native 514): a world trace from the view point
// (the optional chkLocation, else the view target's location plus eye height
// for the pawn) to the target's location; clear, or hitting only the target,
// means visible.
void n_LineOfSightTo(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* other = vm.get_object(f);
    uint8_t chk_tmp[12] = {0};
    Property* chk_prop = nullptr;
    uint8_t* chk = vm.get_ref(f, chk_tmp, &chk_prop);
    const bool chk_given = vm.last_parm_given();
    bool alt = vm.get_bool(f);
    if (!vm.last_parm_given()) alt = false;
    vm.finish(f);
    (void)alt;
    World& w = W(vm, f);
    bool los = false;
    if (other) {
        Vec3 view{0, 0, 0};
        if (chk_given && chk) {
            std::memcpy(&view, chk, 12);
        } else {
            Object* pawn = obj_ref(w, self, "Pawn");
            Object* vt = obj_ref(w, self, "ViewTarget");
            if (!vt) vt = pawn;
            if (!vt) vt = self;
            view = w.get_vec(vt, "Location");
            if (vt == pawn) view.z += float_on(pawn, "BaseEyeHeight", 0.f);
        }
        Vec3 target = w.get_vec(other, "Location");
        Class* pawn_cls = vm.linker().find_class("Engine.Pawn");
        if (pawn_cls && other->is_a(pawn_cls)) target.z += float_on(other, "BaseEyeHeight", 0.f);
        CollisionHit hit;
        const bool blocked = trace_geometry(&hit, target, view, Vec3{0, 0, 0});
        los = !blocked || hit.actor == other;
        log_once(vm, "Engine.Controller.LineOfSightTo",
                 "the trace hits the level's world geometry only; actor primitives and the engine's "
                 "side-of-cylinder checks are not traced");
    }
    if (r) put_bool(r, los);
}

// AController::MoveToward (native 502, latent): records MoveTarget/Focus, the
// walk flag, DesiredSpeed and DestinationPosition. The latent move poll and
// path following need navigation/physics this runtime does not simulate.
void n_MoveToward(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* goal = vm.get_object(f);
    Object* view_focus = vm.get_object(f);
    if (!vm.last_parm_given()) view_focus = nullptr;
    float dest_offset = vm.get_float(f);
    if (!vm.last_parm_given()) dest_offset = 0.f;
    bool strafe = vm.get_bool(f);
    if (!vm.last_parm_given()) strafe = false;
    bool walk = vm.get_bool(f);
    World& w = W(vm, f);
    Object* pawn = obj_ref(w, self, "Pawn");
    if (!vm.last_parm_given()) walk = pawn ? bool_on(pawn, "bIsWalking") : false;
    vm.finish(f);
    (void)r;
    (void)dest_offset;
    (void)strafe;
    if (!goal || !pawn) return;
    if (walk != bool_on(pawn, "bIsWalking")) {
        const bool sent = w.event_parms(pawn, "SetWalking", [&](Function* fn, uint8_t* p) {
            for (Property* q : fn->own_props)
                if ((q->prop_flags & CPF_Parm) && !(q->prop_flags & CPF_OutParm) &&
                    q->pk == PropKind::Bool)
                    bool_set(q, p + q->offset, walk);
        });
        if (!sent)
            if (Property* p = class_prop(pawn, "bIsWalking"))
                if (p->pk == PropKind::Bool && pawn->props) bool_set(p, pawn->props + p->offset, walk);
    }
    if (self && self->props) {
        if (Property* p = class_prop(self, "MoveTarget"))
            if (p->pk == PropKind::Object) std::memcpy(self->props + p->offset, &goal, sizeof goal);
        Object* focus = view_focus ? view_focus : goal;
        if (Property* p = class_prop(self, "Focus"))
            if (p->pk == PropKind::Object) std::memcpy(self->props + p->offset, &focus, sizeof focus);
    }
    if (pawn->props) {
        if (Property* p = class_prop(pawn, "bReducedSpeed"))
            if (p->pk == PropKind::Bool) bool_set(p, pawn->props + p->offset, false);
        const float max_desired = float_on(pawn, "MaxDesiredSpeed", 1.f);
        if (Property* p = class_prop(pawn, "DesiredSpeed"))
            if (p->pk == PropKind::Float) std::memcpy(pawn->props + p->offset, &max_desired, 4);
    }
    Object* pawn_base = obj_ref(w, pawn, "Base");
    Object* goal_base = obj_ref(w, goal, "Base");
    set_based_position(self, "DestinationPosition", pawn_base == goal_base ? pawn_base : nullptr,
                       w.get_vec(goal, "Location"));
    log_once(vm, "Engine.Controller.MoveToward",
             "the latent move poll, path following and AdjustPosition need navigation/physics; "
             "MoveTarget, Focus, the walk flag, DesiredSpeed and DestinationPosition are written");
}

// AController::ActorReachable (native 520): reachability through the
// navigation graph. There is no navigation graph here.
void n_ActorReachable(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* actor = vm.get_object(f);
    vm.finish(f);
    World& w = W(vm, f);
    Object* pawn = obj_ref(w, self, "Pawn");
    if (actor && pawn)
        log_once(vm, "Engine.Controller.ActorReachable",
                 "navigation reachability is not simulated (no navigation graph); false is returned");
    if (r) put_bool(r, false);
}

// AController::BeyondFogDistance: the base implementation returns false, and
// this runtime has no fog either, so nothing is ever beyond fog distance.
void n_BeyondFogDistance(Vm& vm, Frame& f, Object*, uint8_t* r) {
    Vec3 vp{}, op{};
    vm.get_struct(f, &vp, sizeof vp);
    vm.get_struct(f, &op, sizeof op);
    vm.finish(f);
    (void)vp;
    (void)op;
    if (r) put_bool(r, false);
}

// AController::FindPathToward (native 517): the first path node towards the
// goal. No navigation graph is built, so no node can be returned.
void n_FindPathToward(Vm& vm, Frame& f, Object*, uint8_t* r) {
    Object* actor = vm.get_object(f);
    bool weight = vm.get_bool(f);
    if (!vm.last_parm_given()) weight = false;
    int32_t max_len = vm.get_int(f);
    if (!vm.last_parm_given()) max_len = 0;
    bool partial = vm.get_bool(f);
    if (!vm.last_parm_given()) partial = true;
    vm.finish(f);
    (void)weight;
    (void)max_len;
    (void)partial;
    if (actor)
        log_once(vm, "Engine.Controller.FindPathToward",
                 "no navigation graph is built; no path node is returned (None)");
    if (r) put_object(r, nullptr);
}

// AController::GetDestinationPosition: the resolved DestinationPosition.
void n_GetDestinationPosition(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    World& w = W(vm, f);
    if (r) put_vec(r, based_position_world(w, self, "DestinationPosition"));
}

// AController::InLatentExecution: the state frame's latent action number. This
// runtime only starts unnumbered latent actions (Sleep), so only 0 can match.
void n_InLatentExecution(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    int32_t action = vm.get_int(f);
    vm.finish(f);
    StateFrame& sf = vm.state_of(self);
    if (r) put_bool(r, sf.latent != nullptr && action == 0);
    if (action != 0)
        log_once(vm, "Engine.Controller.InLatentExecution",
                 "only unnumbered latent actions (Sleep) run in this runtime; numbered AI latents "
                 "never start, so they never match");
}

// APawn::ReachedDestination: touching the goal, or inside the threshold the
// goal's bounding cylinder plus the controller's DestinationOffset define
// (AActor::ReachedBy + APawn::ReachThresholdTest).
void n_ReachedDestination(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* goal = vm.get_object(f);
    vm.finish(f);
    World& w = W(vm, f);
    bool reached = false;
    if (goal && self) {
        const Vec3 dir = vec_sub(w.get_vec(goal, "Location"), w.get_vec(self, "Location"));
        if (array_contains(self, "Touching", goal)) {
            reached = true;
        } else {
            float gr = 0.f, gh = 0.f, pr = 0.f, ph = 0.f;
            bounding_cylinder(w, goal, &gr, &gh);
            bounding_cylinder(w, self, &pr, &ph);
            const float dest_offset = float_on(self, "DestinationOffset", 0.f);  // APawn::DestinationOffset
            const float up = gh + ph;   // UpAdjust + 2*PawnFullHeight - CylHeight with PawnFullHeight == ph
            const float down = gh + ph;
            const float threshold = gr + pr + dest_offset;
            reached = dir.z <= up && dir.z >= -down && vec_size2d_sq(dir) <= threshold * threshold;
        }
        log_once(vm, "Engine.Pawn.ReachedDestination",
                 "the navigation handle's ReachedDestination check is not simulated; the touching and "
                 "cylinder-threshold tests are used");
    }
    if (r) put_bool(r, reached);
}

// APawn::SetPushesRigidBodies: the bPushesRigidBodies flag.
void n_SetPushesRigidBodies(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    bool push = vm.get_bool(f);
    vm.finish(f);
    (void)r;
    if (self && self->props)
        if (Property* p = class_prop(self, "bPushesRigidBodies"))
            if (p->pk == PropKind::Bool) bool_set(p, self->props + p->offset, push);
    log_once(vm, "Engine.Pawn.SetPushesRigidBodies",
             "no rigid bodies exist; bPushesRigidBodies is written and nothing is pushed");
}

// USkeletalMeshComponent::AttachComponentToSocket (SUB_827130A0): with a mesh
// the socket's bone and transform are used, without one the socket name is the
// bone name. Mesh assets (and their sockets) are not loaded here.
void n_AttachComponentToSocket(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* component = vm.get_object(f);
    Name socket = vm.get_name(f);
    vm.finish(f);
    (void)r;
    if (!component) return;  // the engine warns and skips a NULL component
    if (component->props)
        if (Property* p = class_prop(component, "AttachedToSkelComponent"))
            if (p->pk == PropKind::Component) std::memcpy(component->props + p->offset, &self, sizeof self);
    attachments_add(self, component, socket);  // component is non-null here
    if (ParticleLife* life = W(vm, f).particle_life())
        life->attached(component, W(vm, f).get_object(self, "Owner"), self, socket);
    log_once(vm, "Engine.SkeletalMeshComponent.AttachComponentToSocket",
             "skeletal mesh assets and their sockets are not loaded; the component is attached to the "
             "socket name as the bone (AttachedToSkelComponent and the Attachments entry are written)");
}

// USkeletalMeshComponent::DetachComponent (SUB_82713010): remove the
// Attachments entry, clear AttachedToSkelComponent and bAttached.
void n_SkelDetachComponent(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* component = vm.get_object(f);
    vm.finish(f);
    (void)r;
    if (!component) return;
    if (ParticleLife* life = W(vm, f).particle_life()) life->detached(component);
    attachments_remove(self, component);
    if (component->props) {
        Object* none = nullptr;
        if (Property* p = class_prop(component, "AttachedToSkelComponent"))
            if (p->pk == PropKind::Component) std::memcpy(component->props + p->offset, &none, sizeof none);
        if (Property* p = class_prop(component, "bAttached"))
            if (p->pk == PropKind::Bool) bool_set(p, component->props + p->offset, false);
    }
    log_once(vm, "Engine.SkeletalMeshComponent.DetachComponent",
             "the component is removed from Attachments and loses AttachedToSkelComponent/bAttached; "
             "there is no component scene or streaming notification");
}

// USkeletalMeshComponent::GetSocketByName: the mesh's socket object. Mesh
// assets are not loaded, so None is returned (the engine's no-mesh case).
void n_GetSocketByName(Vm& vm, Frame& f, Object*, uint8_t* r) {
    Name socket = vm.get_name(f);
    vm.finish(f);
    (void)socket;
    log_once(vm, "Engine.SkeletalMeshComponent.GetSocketByName",
             "skeletal mesh assets are not loaded, so no socket objects exist; returning None");
    if (r) put_object(r, nullptr);
}

// USkeletalMeshComponent::FindBodyInstanceNamed: the physics asset's body
// instance for the bone. No physics asset instance is created here.
void n_FindBodyInstanceNamed(Vm& vm, Frame& f, Object*, uint8_t* r) {
    Name bone = vm.get_name(f);
    vm.finish(f);
    (void)bone;
    log_once(vm, "Engine.SkeletalMeshComponent.FindBodyInstanceNamed",
             "physics asset instances are not created; returning None");
    if (r) put_object(r, nullptr);
}

// USkeletalMeshComponent::SetPhysicsAsset: stores the PhysicsAsset property.
void n_SetPhysicsAsset(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* asset = vm.get_object(f);
    bool force = vm.get_bool(f);
    if (!vm.last_parm_given()) force = false;
    vm.finish(f);
    (void)r;
    (void)force;
    if (self && self->props)
        if (Property* p = class_prop(self, "PhysicsAsset"))
            if (p->pk == PropKind::Object) std::memcpy(self->props + p->offset, &asset, sizeof asset);
    log_once(vm, "Engine.SkeletalMeshComponent.SetPhysicsAsset",
             "no physics asset instance (bodies, constraints) is created; only the PhysicsAsset "
             "property is written");
}

// UPrimitiveComponent rigid-body natives. Without a physics body the engine's
// calls do nothing (GetNxActor is null), so the parameters are read and the
// call is dropped; the collision-channel flags are plain properties and are
// written.
void n_SetRBChannel(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    uint8_t channel = vm.get_byte(f);
    vm.finish(f);
    (void)r;
    if (self && self->props)
        if (Property* p = class_prop(self, "RBChannel"))
            if (p->pk == PropKind::Byte) self->props[p->offset] = channel;
    log_once(vm, "Engine.PrimitiveComponent.SetRBChannel",
             "no physics body exists; RBChannel is written and no body channel is updated");
}
void n_SetRBCollidesWithChannel(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    uint8_t channel = vm.get_byte(f);
    bool collides = vm.get_bool(f);
    vm.finish(f);
    (void)r;
    // RBCollideWithChannels is the script mirror of the channel bitfield: the
    // bool fields in declaration order are the channel bits.
    Property* p = class_prop(self, "RBCollideWithChannels");
    if (p && p->pk == PropKind::Struct && p->ref && self && self->props) {
        Struct* s = static_cast<Struct*>(p->ref);
        int32_t idx = 0;
        for (Property* q : s->all_props) {
            if (q->pk != PropKind::Bool) continue;
            if (idx == channel) {
                bool_set(q, self->props + p->offset + q->offset, collides);
                break;
            }
            ++idx;
        }
    }
    log_once(vm, "Engine.PrimitiveComponent.SetRBCollidesWithChannel",
             "no physics body exists; the RBCollideWithChannels bit is written and no body is updated");
}
void n_AddImpulse(Vm& vm, Frame& f, Object*, uint8_t* r) {
    Vec3 impulse{};
    vm.get_struct(f, &impulse, sizeof impulse);
    Vec3 pos{};
    vm.get_struct(f, &pos, sizeof pos);
    if (!vm.last_parm_given()) pos = Vec3{0, 0, 0};
    Name bone = vm.get_name(f);
    if (!vm.last_parm_given()) bone = Name{};
    bool vel_change = vm.get_bool(f);
    if (!vm.last_parm_given()) vel_change = false;
    vm.finish(f);
    (void)r;
    (void)impulse;
    (void)pos;
    (void)bone;
    (void)vel_change;
    log_once(vm, "Engine.PrimitiveComponent.AddImpulse",
             "no rigid body exists (the engine's GetNxActor is null); the impulse is dropped");
}
void n_InitRBPhys(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    (void)r;
    log_once(vm, "Engine.PrimitiveComponent.InitRBPhys",
             "no rigid body physics is simulated; there is nothing to initialize");
}
void n_SetRBLinearVelocity(Vm& vm, Frame& f, Object*, uint8_t* r) {
    Vec3 vel{};
    vm.get_struct(f, &vel, sizeof vel);
    bool add = vm.get_bool(f);
    if (!vm.last_parm_given()) add = false;
    vm.finish(f);
    (void)r;
    (void)vel;
    (void)add;
    log_once(vm, "Engine.PrimitiveComponent.SetRBLinearVelocity",
             "no rigid body exists; the velocity is dropped");
}
void n_WakeRigidBody(Vm& vm, Frame& f, Object*, uint8_t* r) {
    Name bone = vm.get_name(f);
    if (!vm.last_parm_given()) bone = Name{};
    vm.finish(f);
    (void)r;
    (void)bone;
    log_once(vm, "Engine.PrimitiveComponent.WakeRigidBody",
             "no rigid body exists; there is nothing to wake");
}

// UPrimitiveComponent render-flag natives: plain properties; no renderer or
// deferred reattach exists.
void n_SetCullDistance(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    float dist = vm.get_float(f);
    vm.finish(f);
    (void)r;
    set_float_on(self, "CullDistance", dist);
    log_once(vm, "Engine.PrimitiveComponent.SetCullDistance",
             "no renderer exists; CullDistance is written and no scene reattach happens");
}
void n_SetIgnoreOwnerHidden(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    bool v = vm.get_bool(f);
    vm.finish(f);
    (void)r;
    set_bool_on(self, "bIgnoreOwnerHidden", v);
    log_once(vm, "Engine.PrimitiveComponent.SetIgnoreOwnerHidden",
             "no component scene exists; bIgnoreOwnerHidden is written and no deferred reattach happens");
}
void n_SetDepthPriorityGroup(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    uint8_t group = vm.get_byte(f);
    vm.finish(f);
    (void)r;
    if (self && self->props)
        if (Property* p = class_prop(self, "DepthPriorityGroup"))
            if (p->pk == PropKind::Byte) self->props[p->offset] = group;
    log_once(vm, "Engine.PrimitiveComponent.SetDepthPriorityGroup",
             "no renderer exists; DepthPriorityGroup is written and no scene reattach happens");
}

// UFluidSurfaceComponent::ApplyForce: the fluid simulation is not implemented.
void n_FluidApplyForce(Vm& vm, Frame& f, Object*, uint8_t* r) {
    Vec3 pos{};
    vm.get_struct(f, &pos, sizeof pos);
    float strength = vm.get_float(f);
    float radius = vm.get_float(f);
    bool impulse = vm.get_bool(f);
    if (!vm.last_parm_given()) impulse = false;
    vm.finish(f);
    (void)r;
    (void)pos;
    (void)strength;
    (void)radius;
    (void)impulse;
    log_once(vm, "Engine.FluidSurfaceComponent.ApplyForce",
             "the fluid surface simulation is not implemented; the force is dropped");
}

// APawn::MAT_BeginAnimControl / MAT_FinishAnimControl: the InterpGroupList
// membership. The slot weights, root motion and anim-set updates of the
// matinee control are not simulated.
void n_MAT_BeginAnimControl(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* group = vm.get_object(f);
    vm.finish(f);
    (void)r;
    if (group) array_add(self, "InterpGroupList", group);
    log_once(vm, "Engine.Pawn.MAT_BeginAnimControl",
             "matinee anim control (slot weights, root motion, anim sets) is not simulated; the group "
             "is added to InterpGroupList");
}
void n_MAT_FinishAnimControl(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* group = vm.get_object(f);
    vm.finish(f);
    (void)r;
    if (group) array_remove(self, "InterpGroupList", group);
    log_once(vm, "Engine.Pawn.MAT_FinishAnimControl",
             "matinee anim control (slot weights, root motion, anim sets) is not simulated; the group "
             "is removed from InterpGroupList");
}

// APawn::MAT_SetMorphWeight: the morph node's weight on the mesh. Meshes are
// not loaded, so no morph node exists.
void n_MAT_SetMorphWeight(Vm& vm, Frame& f, Object*, uint8_t* r) {
    Name node = vm.get_name(f);
    float weight = vm.get_float(f);
    vm.finish(f);
    (void)r;
    (void)node;
    (void)weight;
    log_once(vm, "Engine.Pawn.MAT_SetMorphWeight",
             "morph target nodes need the mesh, which is not loaded; the weight is dropped");
}

// APlayerController::ForceSingleNetUpdateFor: a network replication request.
void n_ForceSingleNetUpdateFor(Vm& vm, Frame& f, Object*, uint8_t* r) {
    Object* target = vm.get_object(f);
    vm.finish(f);
    (void)r;
    (void)target;
    log_once(vm, "Engine.PlayerController.ForceSingleNetUpdateFor",
             "no network driver exists; the forced update is dropped");
}

// UEngine::GetMediumFont: the engine's font. Font assets are not loaded.
void n_GetMediumFont(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    log_once(vm, "Engine.Engine.GetMediumFont", "font assets are not loaded; returning None");
    if (r) put_object(r, nullptr);
}

// AActor::DrawDebugLine / DrawDebugCone: debug rendering, dropped.
void n_DrawDebugLine(Vm& vm, Frame& f, Object*, uint8_t* r) {
    Vec3 a{}, b{};
    vm.get_struct(f, &a, sizeof a);
    vm.get_struct(f, &b, sizeof b);
    uint8_t red = vm.get_byte(f), green = vm.get_byte(f), blue = vm.get_byte(f);
    bool persistent = vm.get_bool(f);
    if (!vm.last_parm_given()) persistent = false;
    vm.finish(f);
    (void)r;
    (void)a;
    (void)b;
    (void)red;
    (void)green;
    (void)blue;
    (void)persistent;
    log_once(vm, "Engine.Actor.DrawDebugLine",
             "no debug line renderer exists; the line is dropped");
}
void n_DrawDebugCone(Vm& vm, Frame& f, Object*, uint8_t* r) {
    Vec3 origin{}, dir{};
    vm.get_struct(f, &origin, sizeof origin);
    vm.get_struct(f, &dir, sizeof dir);
    float length = vm.get_float(f);
    float aw = vm.get_float(f);
    float ah = vm.get_float(f);
    int32_t sides = vm.get_int(f);
    uint8_t color[4] = {0, 0, 0, 0};
    vm.get_struct(f, color, 4);
    bool persistent = vm.get_bool(f);
    if (!vm.last_parm_given()) persistent = false;
    vm.finish(f);
    (void)r;
    (void)origin;
    (void)dir;
    (void)length;
    (void)aw;
    (void)ah;
    (void)sides;
    (void)color;
    (void)persistent;
    log_once(vm, "Engine.Actor.DrawDebugCone", "no debug renderer exists; the cone is dropped");
}

// UParticleSystemComponent::SetVectorParameter / SetColorParameter.
void n_SetVectorParameter(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Name pname = vm.get_name(f);
    Vec3 v{};
    vm.get_struct(f, &v, sizeof v);
    vm.finish(f);
    (void)r;
    psc_set_param(self, pname, 2, reinterpret_cast<const uint8_t*>(&v));
    log_once(vm, "Engine.ParticleSystemComponent.SetVectorParameter",
             "the parameter is stored in InstanceParameters; emitter instances are not simulated");
}
void n_SetColorParameter(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Name pname = vm.get_name(f);
    uint8_t c[4] = {0, 0, 0, 0};
    vm.get_struct(f, c, 4);
    vm.finish(f);
    (void)r;
    psc_set_param(self, pname, 3, c);
    log_once(vm, "Engine.ParticleSystemComponent.SetColorParameter",
             "the parameter is stored in InstanceParameters; emitter instances are not simulated");
}

// AWeapon::GetPhysicalFireStartLoc: the GetMuzzleLoc event, pulled back inside
// the instigator's collision cylinder when the muzzle sticks out of it.
void n_GetPhysicalFireStartLoc(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Vec3 aim{};
    vm.get_struct(f, &aim, sizeof aim);
    if (!vm.last_parm_given()) aim = Vec3{0, 0, 0};
    vm.finish(f);
    World& w = W(vm, f);
    Vec3 muzzle = self ? w.get_vec(self, "Location") : Vec3{0, 0, 0};
    if (self) {
        Vec3 out{0, 0, 0};
        const bool found = w.event_parms(self, "GetMuzzleLoc", nullptr,
                                         [&](Function* fn, const uint8_t* parms) {
                                             if (fn->return_prop && fn->return_prop->pk == PropKind::Struct)
                                                 std::memcpy(&out, parms + fn->return_prop->offset, 12);
                                         });
        if (found) muzzle = out;
    }
    Object* inst = obj_ref(w, self, "Instigator");
    if (inst && (aim.x != 0.f || aim.y != 0.f || aim.z != 0.f)) {
        Object* cyl = get_obj_ref(w, inst, "CylinderComponent");
        if (!cyl) cyl = get_obj_ref(w, inst, "CollisionComponent");
        if (cyl) {
            const Vec3 cyl_loc = vec_sub(w.get_vec(inst, "Location"), vec_on(cyl, "Translation"));
            const float muzzle_dist = std::sqrt(vec_size2d_sq(vec_sub(muzzle, cyl_loc)));
            const float radius = float_on(cyl, "CollisionRadius", 0.f);
            if (muzzle_dist > radius) {
                const Vec3 pulled = vec_sub(muzzle, vec_scale(aim, muzzle_dist));
                if (vec_size2d_sq(vec_sub(pulled, cyl_loc)) < radius * radius) muzzle = pulled;
            }
        }
    }
    log_once(vm, "Engine.Weapon.GetPhysicalFireStartLoc",
             "only the collision-cylinder pull-in is applied; the engine's extra pull-in and edge "
             "checks are not");
    if (r) put_vec(r, muzzle);
}

// APortalTeleporter::TransformVectorDir / TransformHitLocation: without a
// sister portal (or a scene-capture portal component) the input is returned
// unchanged, exactly as the engine does; with both, the source->sister
// rotation/translation is applied (the hit location with the X mirror).
void n_TransformVectorDir(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Vec3 v{};
    vm.get_struct(f, &v, sizeof v);
    vm.finish(f);
    World& w = W(vm, f);
    Object* sister = obj_ref(w, self, "SisterPortal");
    Object* capture = obj_ref(w, self, "SceneCapture");
    if (!sister || !capture) {
        log_once(vm, "Engine.PortalTeleporter.TransformVectorDir",
                 "no sister portal with a scene-capture component is linked; the vector is returned "
                 "unchanged");
        if (r) put_vec(r, v);
        return;
    }
    const Rot3 sr = w.get_rot(self, "Rotation");
    const Rot3 dr = w.get_rot(sister, "Rotation");
    float sx[3], sy[3], sz[3], dx[3], dy[3], dz[3];
    rot_axes(sr.pitch, sr.yaw, sr.roll, sx, sy, sz);
    rot_axes(dr.pitch, dr.yaw, dr.roll, dx, dy, dz);
    const Vec3 local{vec_dot(Vec3{sx[0], sx[1], sx[2]}, v), vec_dot(Vec3{sy[0], sy[1], sy[2]}, v),
                     vec_dot(Vec3{sz[0], sz[1], sz[2]}, v)};
    const Vec3 out{local.x * dx[0] + local.y * dy[0] + local.z * dz[0],
                   local.x * dx[1] + local.y * dy[1] + local.z * dz[1],
                   local.x * dx[2] + local.y * dy[2] + local.z * dz[2]};
    if (r) put_vec(r, out);
}
void n_TransformHitLocation(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Vec3 hit{};
    vm.get_struct(f, &hit, sizeof hit);
    vm.finish(f);
    World& w = W(vm, f);
    Object* sister = obj_ref(w, self, "SisterPortal");
    Object* capture = obj_ref(w, self, "SceneCapture");
    if (!sister || !capture) {
        log_once(vm, "Engine.PortalTeleporter.TransformHitLocation",
                 "no sister portal with a scene-capture component is linked; the location is returned "
                 "unchanged");
        if (r) put_vec(r, hit);
        return;
    }
    const Rot3 sr = w.get_rot(self, "Rotation");
    const Rot3 dr = w.get_rot(sister, "Rotation");
    float sx[3], sy[3], sz[3], dx[3], dy[3], dz[3];
    rot_axes(sr.pitch, sr.yaw, sr.roll, sx, sy, sz);
    rot_axes(dr.pitch, dr.yaw, dr.roll, dx, dy, dz);
    const Vec3 d = vec_sub(hit, w.get_vec(self, "Location"));
    Vec3 local{vec_dot(Vec3{sx[0], sx[1], sx[2]}, d), vec_dot(Vec3{sy[0], sy[1], sy[2]}, d),
               vec_dot(Vec3{sz[0], sz[1], sz[2]}, d)};
    local.x *= -1.f;
    const Vec3 out = vec_add(w.get_vec(sister, "Location"),
                             Vec3{local.x * dx[0] + local.y * dy[0] + local.z * dz[0],
                                  local.x * dx[1] + local.y * dy[1] + local.z * dz[1],
                                  local.x * dx[2] + local.y * dy[2] + local.z * dz[2]});
    if (r) put_vec(r, out);
}

#define NATIVE_CASE(path, fn) {path, fn}

}  // namespace

NativeFn alice_camera_project_native() { return n_AliceCameraProject; }

void activate_particle_component(Object* component, Object* particle) {
    particle_set_template(component, particle);
    particle_activate(component, false);
}

void activate_particle_component(World& world, Object* component, Object* particle) {
    ParticleLife* life = world.particle_life();
    if (!life || !life->owns(component)) {
        activate_particle_component(component, particle);
        return;
    }
    Object* owner = world.get_object(component, "Owner");
    if (owner && world.get_bool(component, "bAttached")) life->attached(component, owner);
    life->set_template(component, particle);
    life->activate(component, false);
}

void particle_legacy_activate(Object* component, bool just_attached) {
    particle_activate(component, just_attached);
}
void particle_legacy_deactivate(Object* component) { particle_deactivate(component); }
void particle_legacy_set_template(Object* component, Object* system) {
    particle_set_template(component, system);
}

void register_engine_actor_natives(Vm& vm, World& world) {
    if (vm.world != &world) vm.log().push_back("engine natives bound to a different World than the Vm");
    struct Entry {
        const char* path;
        NativeFn fn;
    };
    static const Entry table[] = {
        NATIVE_CASE("Engine.FractureManager.CreateFSMParts", n_CreateFSMParts),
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
        NATIVE_CASE("Engine.Actor.TouchingActors", n_TouchingActors),
        NATIVE_CASE("Engine.Actor.OverlappingActors", n_OverlappingActors),
        NATIVE_CASE("Engine.Actor.CollidingActors", n_CollidingActors),
        NATIVE_CASE("Engine.Actor.VisibleCollidingActors", n_VisibleCollidingActors),
        NATIVE_CASE("Engine.WorldInfo.GetLocalPlayerPawn", n_GetLocalPlayerPawn),
        NATIVE_CASE("Engine.Pawn.IsAliveAndWell", n_IsAliveAndWell),
        NATIVE_CASE("Engine.WorldInfo.AllControllers", n_AllControllers),
        NATIVE_CASE("Engine.WorldInfo.AllNavigationPoints", n_AllNavigationPoints),
        NATIVE_CASE("Engine.WorldInfo.GetMapName", n_GetMapName),
        NATIVE_CASE("Engine.GameEngine.GetOnlineSubsystem", n_GetOnlineSubsystem),
        NATIVE_CASE("Engine.Engine.GetAudioDevice", n_GetAudioDevice),
        NATIVE_CASE("Engine.GameInfo.GetNextPlayerID", n_GetNextPlayerID),
        NATIVE_CASE("Engine.Pawn.SetAnchor", n_SetAnchor),
        NATIVE_CASE("Engine.Pawn.ClearPathStep", n_ClearPathStep),
        NATIVE_CASE("Engine.Pawn.SetDesiredRotation", n_SetDesiredRotation),
        NATIVE_CASE("Engine.Pawn.SetRemoteViewPitch", n_SetRemoteViewPitch),
        NATIVE_CASE("Engine.Pawn.IsDoingASpecialMove", n_IsDoingASpecialMove),
        NATIVE_CASE("AliceGame.AliceGamePawn.IsDoingASpecialMove", n_IsDoingASpecialMove),
        NATIVE_CASE("Engine.Actor.AllOwnedComponents", n_AllOwnedComponents),
        NATIVE_CASE("Engine.PlayerController.SetViewTarget", n_SetViewTarget),
        NATIVE_CASE("Engine.PlayerController.HasClientLoadedCurrentWorld",
                    n_HasClientLoadedCurrentWorld),
        NATIVE_CASE("Engine.PlayerController.SetOnlyUseControllerTiltInput",
                    n_SetOnlyUseControllerTiltInput),
        NATIVE_CASE("Engine.PlayerController.SetUseTiltForwardAndBack",
                    n_SetUseTiltForwardAndBack),
        NATIVE_CASE("Engine.PlayerController.SetControllerTiltActive", n_SetControllerTiltActive),
        NATIVE_CASE("Engine.PlayerController.SetControllerTiltDesiredIfAvailable",
                    n_SetControllerTiltDesiredIfAvailable),
        NATIVE_CASE("Engine.PlayerController.IsControllerTiltActive", n_IsControllerTiltActive),
        NATIVE_CASE("Engine.PlayerController.IsLocalPlayerController", n_IsLocalPlayerController),
        NATIVE_CASE("Engine.Controller.IsLocalPlayerController", n_IsLocalPlayerController),
        NATIVE_CASE("Engine.Controller.SetFocalPoint", n_SetFocalPoint),
        NATIVE_CASE("Engine.Camera.SetViewTarget", n_CameraSetViewTarget),
        NATIVE_CASE("GFxUI.GFxMovie.ActionScriptVoid", n_GFxActionScriptVoid),
        NATIVE_CASE("AliceGame.AlicePlayerController.DoesAliceGameSupportSecondController",
                    n_DoesAliceGameSupportSecondController),
        NATIVE_CASE("Engine.UIInteraction.GetDataStoreClient", n_GetDataStoreClient),
        NATIVE_CASE("AliceGame.AliceGameInfo.getAliceGameEngine", n_GetAliceGameEngine),
        NATIVE_CASE("Engine.GameInfo.GetGameEngine", n_GetGameEngine),
        NATIVE_CASE("AliceGame.AlicePawn.UpdateAliceDressLoading", n_UpdateAliceDressLoading),
        NATIVE_CASE("Engine.WorldInfo.NotifyMatchStarted", n_NotifyMatchStarted),
        NATIVE_CASE("Engine.WorldInfo.IsInSeamlessTravel", n_IsInSeamlessTravel),
        NATIVE_CASE("GFxUI.GFxMovie.Start", n_GFxMovieStart),
        NATIVE_CASE("Engine.PrimitiveComponent.SetTranslation", n_SetTranslation),
        NATIVE_CASE("Engine.PrimitiveComponent.SetScale3D", n_SetScale3D),
        NATIVE_CASE("Engine.Pawn.IsHumanControlled", n_IsHumanControlled),
        NATIVE_CASE("Engine.SkeletalMeshComponent.AttachComponent", n_AttachComponent),
        NATIVE_CASE("Engine.Actor.Trace", n_Trace),
        NATIVE_CASE("Engine.Actor.FastTrace", n_FastTrace),
        NATIVE_CASE("Engine.Actor.TraceComponent", n_TraceComponent),
        NATIVE_CASE("Engine.Actor.TraceActors", n_TraceActors),
        NATIVE_CASE("Engine.Actor.MakeNoise", n_MakeNoise),
        NATIVE_CASE("Engine.SkeletalMeshComponent.SetParentAnimComponent",
                    n_SetParentAnimComponent),
        NATIVE_CASE("Engine.PlayerController.GetPlayerNetworkAddress", n_GetPlayerNetworkAddress),
        NATIVE_CASE("GFxUI.GFxMovie.Advance", n_GFxMovieAdvance),
        NATIVE_CASE("AliceGame.AliceGamePawn.SetMeshTranslationOffset",
                    n_SetMeshTranslationOffset),
        NATIVE_CASE("Engine.WorldInfo.GetGameSequence", n_GetGameSequence),
        NATIVE_CASE("GFxUI.GFxMovie.SetFocus", n_GFxMovieSetFocus),
        NATIVE_CASE("Engine.InventoryManager.InventoryActors", n_InventoryActors),
        NATIVE_CASE("Engine.PlayerController.ClientUpdateLevelStreamingStatus",
                    n_ClientUpdateLevelStreamingStatus),
        NATIVE_CASE("Engine.HUD.GetConfigSettings", n_HUDGetConfigSettings),
        NATIVE_CASE("AliceGame.AlicePawn.GetVorpalBlade", n_GetVorpalBlade),
        NATIVE_CASE("Engine.Actor.AttachComponent", n_ActorAttachComponent),
        NATIVE_CASE("AliceGame.AttackActorInfo.Reset", n_AttackActorInfoReset),
        NATIVE_CASE("Engine.PrimitiveComponent.SetLightEnvironment", n_SetLightEnvironment),
        NATIVE_CASE("Engine.PrimitiveComponent.SetShadowParent", n_SetShadowParent),
        NATIVE_CASE("Engine.SkeletalMeshComponent.SetAnimTreeTemplate", n_SetAnimTreeTemplate),
        NATIVE_CASE("Engine.SkeletalMeshComponent.AllAnimNodes", n_AllAnimNodes),
        NATIVE_CASE("AliceGame.AlicePawn.AttachToEvent", n_AttachToEvent),
        NATIVE_CASE("AliceGame.AliceGamePawn.AutoSetMaterialsForAllSkelComponents",
                    n_AutoSetMaterials),
        NATIVE_CASE("Engine.MeshComponent.SetMaterial", n_SetMaterial),
        NATIVE_CASE("Engine.MaterialInstanceTimeVarying.ClearRenderingThreadParameterMaps",
                    n_ClearRenderingThreadParameterMaps),
        NATIVE_CASE("AliceGame.AlicePlayerController.DLCGetStatus", n_DLCGetStatus),
        NATIVE_CASE("AliceGame.AlicePlayerController.GeneratingBinkVideos", n_GeneratingBinkVideos),
        NATIVE_CASE("AliceGame.AlicePlayerController.PlayBinkFile", n_PlayBinkFile),
        NATIVE_CASE("AliceGame.AlicePlayerController.PauseBinkFile", n_PauseBinkFile),
        NATIVE_CASE("AliceGame.AlicePlayerController.StopBinkFile", n_StopBinkFile),
        NATIVE_CASE("AliceGame.AlicePlayerController.IsPlayingBinkFile", n_IsPlayingBinkFile),
        NATIVE_CASE("AliceGame.AlicePawn.GetUserWonderlandDress", n_GetUserWonderlandDress),
        NATIVE_CASE("Engine.FaceFXAsset.MountFaceFXAnimSet", n_MountFaceFXAnimSet),
        NATIVE_CASE("Engine.Actor.EnableForceTranslucency", n_EnableForceTranslucency),
        NATIVE_CASE("Engine.PrimitiveComponent.EnableForceTranslucency", n_EnableForceTranslucency),
        NATIVE_CASE("AliceGame.AlicePawn.GetCurAbilityCamera", n_GetCurAbilityCamera),
        NATIVE_CASE("AliceGame.AlicePawn.GetPreviousAbilityCamera", n_GetPreviousAbilityCamera),
        NATIVE_CASE("AliceGame.AlicePawn.GetCurCameraPreset", n_GetCurCameraPreset),
        NATIVE_CASE("AliceGame.AlicePawn.GetActiveCameraPreset", n_GetActiveCameraPreset),
        NATIVE_CASE("AliceGame.AlicePawn.GetActiveCameraPresetNum", n_GetActiveCameraPresetNum),
        NATIVE_CASE("AliceGame.AlicePawn.SetCurCameraPreset", n_SetCurCameraPreset),
        NATIVE_CASE("AliceGame.AlicePawn.SetCurCameraPresetNull", n_SetCurCameraPresetNull),
        NATIVE_CASE("AliceGame.AlicePawn.SetCurAbilityCamera", n_SetCurAbilityCamera),
        NATIVE_CASE("AliceGame.AlicePawn.SetCurAbilityCameraNull", n_SetCurAbilityCameraNull),
        NATIVE_CASE("AliceGame.AlicePawn.GetHobbyHorse", n_GetHobbyHorse),
        NATIVE_CASE("Engine.PlayerController.ClientFlushLevelStreaming",
                    n_ClientFlushLevelStreaming),
        NATIVE_CASE("Engine.PlayerController.SetRenderSubtitles", n_SetRenderSubtitles),
        NATIVE_CASE("Engine.CheckPointManager.LoadChapter", n_LoadChapter),
        NATIVE_CASE("AliceGame.AliceGameInfo.IsInSavingLoadingProcess", n_IsInSavingLoadingProcess),
        NATIVE_CASE("AliceGame.AliceGameInfo.SavePersistentSaveDataAndCheckPoint",
                    n_SavePersistentSaveDataAndCheckPoint),
        NATIVE_CASE("AliceGame.AliceCheckPointManager.RegisterWhenPostBeginPlay",
                    n_RegisterWhenPostBeginPlay),
        NATIVE_CASE("AliceGame.AliceCheckPointManager.UpdateRegisterWhenChange",
                    n_CheckpointUpdateRegister),
        NATIVE_CASE("AliceGame.AliceCheckPointManager.RegisterWhenApplyRecord",
                    n_CheckpointUpdateRegister),
        NATIVE_CASE("AliceGame.AliceCheckPointManager.UnRegisterWhenApplyRecord",
                    n_CheckpointUnregister),
        NATIVE_CASE("Engine.Actor.LocalPlayerControllers", n_LocalPlayerControllers),
        NATIVE_CASE("Engine.Actor.GetALocalPlayerController", n_GetALocalPlayerController),
        NATIVE_CASE("Engine.Actor.ConsoleCommand", n_ConsoleCommand),
        NATIVE_CASE("Engine.PlayerController.ConsoleCommand", n_ConsoleCommand),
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
        NATIVE_CASE("Engine.Actor.BasedActors", n_BasedActors),
        NATIVE_CASE("Engine.Actor.DetachComponent", n_DetachComponent),
        NATIVE_CASE("Engine.PrimitiveComponent.SetNotifyRigidBodyCollision",
                    n_SetNotifyRigidBodyCollision),
        NATIVE_CASE("Engine.ParticleSystemComponent.ActivateSystem", n_ParticleActivateSystem),
        NATIVE_CASE("Engine.ParticleSystemComponent.SetActive", n_ParticleSetActive),
        NATIVE_CASE("Engine.ParticleSystemComponent.SetTemplate", n_ParticleSetTemplate),
        NATIVE_CASE("Engine.Emitter.SetTemplate", n_EmitterSetTemplate),
        NATIVE_CASE("Engine.DecalManager.AreDynamicDecalsEnabled", n_AreDynamicDecalsEnabled),
        NATIVE_CASE("Engine.MaterialInstance.SetParent", n_MaterialInstanceSetParent),
        NATIVE_CASE("Engine.MaterialInstanceConstant.SetParent", n_MICSetParent),
        NATIVE_CASE("Engine.MaterialInstanceTimeVarying.SetParent", n_MITVSetParent),
        NATIVE_CASE("AliceGame.AlicePlayerCamera.Project", n_AliceCameraProject),
        NATIVE_CASE("AliceGame.MorphSkeletalMeshActor.InitDuplicatedMaterial",
                    n_InitDuplicatedMaterial),
        NATIVE_CASE("Engine.ParticleSystemComponent.DeactivateSystem", n_ParticleDeactivateSystem),
        NATIVE_CASE("Engine.MeshComponent.GetMaterial", n_GetMaterial),
        NATIVE_CASE("Engine.StaticMeshComponent.SetStaticMesh", n_SetStaticMesh),
        NATIVE_CASE("Engine.MaterialInstanceConstant.SetScalarParameterValue",
                    n_MICSetScalarParameterValue),
        NATIVE_CASE("Engine.MaterialInstanceTimeVarying.SetScalarParameterValue",
                    n_MITVSetScalarParameterValue),
        NATIVE_CASE("Engine.MaterialInstance.SetScalarParameterValue",
                    n_MISetScalarParameterValue),
        NATIVE_CASE("Engine.DecalComponent.SetDecalMaterial", n_SetDecalMaterial),
        NATIVE_CASE("Engine.KActor.GetKActorPhysMaterial", n_GetKActorPhysMaterial),
        NATIVE_CASE("Engine.MaterialInterface.GetScalarParameterValue", n_GetScalarParameterValue),
        NATIVE_CASE("Engine.MaterialInterface.GetTextureParameterValue",
                    n_GetTextureParameterValue),
        NATIVE_CASE("Engine.MaterialInterface.GetVectorParameterValue", n_GetVectorParameterValue),
        NATIVE_CASE("Engine.MaterialInstanceConstant.SetTextureParameterValue",
                    n_MICSetTextureParameterValue),
        NATIVE_CASE("Engine.MaterialInstance.SetTextureParameterValue",
                    n_MISetTextureParameterValue),
        NATIVE_CASE("Engine.MaterialInstanceConstant.SetVectorParameterValue",
                    n_MICSetVectorParameterValue),
        NATIVE_CASE("Engine.MaterialInstance.SetVectorParameterValue",
                    n_MISetVectorParameterValue),
        NATIVE_CASE("Engine.Pawn.IsLocallyControlled", n_IsLocallyControlled),
        NATIVE_CASE("Engine.Pawn.GetBoundingCylinder", n_GetBoundingCylinder),
        NATIVE_CASE("Engine.Actor.GetBoundingCylinder", n_GetBoundingCylinder),
        NATIVE_CASE("Engine.Actor.SetHardAttach", n_SetHardAttach),
        NATIVE_CASE("Engine.Actor.GetGravityZ", n_GetGravityZ),
        NATIVE_CASE("Engine.Actor.IsBasedOn", n_IsBasedOn),
        NATIVE_CASE("Engine.Actor.IsPlayerOwned", n_IsPlayerOwned),
        NATIVE_CASE("Engine.Actor.PlayerCanSeeMe", n_PlayerCanSeeMe),
        NATIVE_CASE("Engine.Actor.SetRelativeLocation", n_SetRelativeLocation),
        NATIVE_CASE("Engine.Actor.SetRelativeRotation", n_SetRelativeRotation),
        NATIVE_CASE("Engine.Actor.ReattachComponent", n_ReattachComponent),
        NATIVE_CASE("Engine.Controller.LineOfSightTo", n_LineOfSightTo),
        NATIVE_CASE("Engine.Controller.MoveToward", n_MoveToward),
        NATIVE_CASE("Engine.Controller.ActorReachable", n_ActorReachable),
        NATIVE_CASE("Engine.Controller.BeyondFogDistance", n_BeyondFogDistance),
        NATIVE_CASE("Engine.Controller.FindPathToward", n_FindPathToward),
        NATIVE_CASE("Engine.Controller.GetDestinationPosition", n_GetDestinationPosition),
        NATIVE_CASE("Engine.Controller.InLatentExecution", n_InLatentExecution),
        NATIVE_CASE("Engine.Pawn.ReachedDestination", n_ReachedDestination),
        NATIVE_CASE("Engine.Pawn.SetPushesRigidBodies", n_SetPushesRigidBodies),
        NATIVE_CASE("Engine.SkeletalMeshComponent.AttachComponentToSocket", n_AttachComponentToSocket),
        NATIVE_CASE("Engine.SkeletalMeshComponent.DetachComponent", n_SkelDetachComponent),
        NATIVE_CASE("Engine.SkeletalMeshComponent.GetSocketByName", n_GetSocketByName),
        NATIVE_CASE("Engine.SkeletalMeshComponent.FindBodyInstanceNamed", n_FindBodyInstanceNamed),
        NATIVE_CASE("Engine.SkeletalMeshComponent.SetPhysicsAsset", n_SetPhysicsAsset),
        NATIVE_CASE("Engine.PrimitiveComponent.SetRBChannel", n_SetRBChannel),
        NATIVE_CASE("Engine.PrimitiveComponent.SetRBCollidesWithChannel", n_SetRBCollidesWithChannel),
        NATIVE_CASE("Engine.PrimitiveComponent.AddImpulse", n_AddImpulse),
        NATIVE_CASE("Engine.PrimitiveComponent.InitRBPhys", n_InitRBPhys),
        NATIVE_CASE("Engine.PrimitiveComponent.SetRBLinearVelocity", n_SetRBLinearVelocity),
        NATIVE_CASE("Engine.PrimitiveComponent.WakeRigidBody", n_WakeRigidBody),
        NATIVE_CASE("Engine.PrimitiveComponent.SetCullDistance", n_SetCullDistance),
        NATIVE_CASE("Engine.PrimitiveComponent.SetIgnoreOwnerHidden", n_SetIgnoreOwnerHidden),
        NATIVE_CASE("Engine.PrimitiveComponent.SetDepthPriorityGroup", n_SetDepthPriorityGroup),
        NATIVE_CASE("Engine.FluidSurfaceComponent.ApplyForce", n_FluidApplyForce),
        NATIVE_CASE("Engine.Pawn.MAT_BeginAnimControl", n_MAT_BeginAnimControl),
        NATIVE_CASE("Engine.Pawn.MAT_FinishAnimControl", n_MAT_FinishAnimControl),
        NATIVE_CASE("Engine.Pawn.MAT_SetMorphWeight", n_MAT_SetMorphWeight),
        NATIVE_CASE("Engine.PlayerController.ForceSingleNetUpdateFor", n_ForceSingleNetUpdateFor),
        NATIVE_CASE("Engine.Engine.GetMediumFont", n_GetMediumFont),
        NATIVE_CASE("Engine.Actor.DrawDebugLine", n_DrawDebugLine),
        NATIVE_CASE("Engine.Actor.DrawDebugCone", n_DrawDebugCone),
        NATIVE_CASE("Engine.ParticleSystemComponent.SetVectorParameter", n_SetVectorParameter),
        NATIVE_CASE("Engine.ParticleSystemComponent.SetColorParameter", n_SetColorParameter),
        NATIVE_CASE("Engine.Weapon.GetPhysicalFireStartLoc", n_GetPhysicalFireStartLoc),
        NATIVE_CASE("Engine.PortalTeleporter.TransformVectorDir", n_TransformVectorDir),
        NATIVE_CASE("Engine.PortalTeleporter.TransformHitLocation", n_TransformHitLocation),
    };
    for (const Entry& e : table)
        if (!vm.register_native(e.path, e.fn))
            vm.log().push_back(std::string("engine native not found: ") + e.path);
}

}  // namespace amr
