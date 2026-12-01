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

#include "perf.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "props.h"
#include "actor_collision.h"
#ifdef AMR_HOST_NAVIGATION
#include "animtree.h"
#include "streaming.h"
#include "weapon_contact.h"
#endif
#include "audio_runtime.h"
#include "collision.h"
#include "detmath.h"
#include "kismet.h"
#include "movement.h"
#include "package.h"
#include "player.h"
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

ScriptArray* object_array(Object* owner, const char* field) {
    Property* ap = class_prop(owner, field);
    if (!ap || ap->pk != PropKind::Array || !owner->props) return nullptr;
    Property* inner = prop_inner(ap);
    if (!inner || (inner->pk != PropKind::Object && inner->pk != PropKind::Component) ||
        inner->elem_size != sizeof(Object*)) return nullptr;
    return reinterpret_cast<ScriptArray*>(owner->props + ap->offset);
}

Object* object_array_at(const ScriptArray& arr, int32_t i) {
    Object* item = nullptr;
    std::memcpy(&item, static_cast<uint8_t*>(arr.data) + size_t(i) * sizeof item, sizeof item);
    return item;
}

void object_array_remove_at(ScriptArray& arr, int32_t i) {
    constexpr size_t size = sizeof(Object*);
    auto* slot = static_cast<uint8_t*>(arr.data) + size_t(i) * size;
    std::memmove(slot, slot + size, size_t(arr.num - i - 1) * size);
    array_resize(arr, arr.num - 1, size);
}

bool array_remove(Object* owner, const char* field, Object* item) {
    ScriptArray* arr = object_array(owner, field);
    if (!arr) return false;
    for (int32_t i = 0; i < arr->num; ++i) {
        if (object_array_at(*arr, i) != item) continue;
        object_array_remove_at(*arr, i);
        return true;
    }
    return false;
}

void array_add(Object* owner, const char* field, Object* item) {
    ScriptArray* arr = object_array(owner, field);
    if (!arr) return;
    for (int32_t i = 0; i < arr->num; ++i)
        if (object_array_at(*arr, i) == item) return;
    array_resize(*arr, arr->num + 1, sizeof item);
    std::memcpy(static_cast<uint8_t*>(arr->data) + size_t(arr->num - 1) * sizeof item,
                &item, sizeof item);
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

struct PortalAxes {
    float x[3], y[3], z[3];

    explicit PortalAxes(Rot3 rotation) {
        rot_axes(rotation.pitch, rotation.yaw, rotation.roll, x, y, z);
    }

    Vec3 project(Vec3 direction) const {
        return {direction.x * x[0] + direction.y * x[1] + direction.z * x[2],
                direction.x * y[0] + direction.y * y[1] + direction.z * y[2],
                direction.x * z[0] + direction.y * z[1] + direction.z * z[2]};
    }

    Vec3 expand(Vec3 local) const {
        return {local.x * x[0] + local.y * y[0] + local.z * z[0],
                local.x * x[1] + local.y * y[1] + local.z * z[1],
                local.x * x[2] + local.y * y[2] + local.z * z[2]};
    }
};

Vec3 portal_scale(World& world, Object* actor) {
    const float scalar = world.get_float(actor, "DrawScale");
    const auto axes = world.get_vec(actor, "DrawScale3D");
    return {axes.x * scalar, axes.y * scalar, axes.z * scalar};
}

Object* sister_portal(World& world, Object* portal) {
    auto* capture = obj_ref(world, portal, "SceneCapture");
    auto* capture_class = world.linker().find_class("Engine.SceneCapturePortalComponent");
    if (!capture || !capture->is_a(capture_class)) return nullptr;
    return world.get_object(portal, "SisterPortal");
}

// The direction path uses orientation only. A hit point goes through the
// actor transforms, including PrePivot, and reflects across the portal plane.
void n_TransformPortalDirection(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    Vec3 value{};
    vm.get_struct(f, &value, sizeof value);
    vm.finish(f);
    World& world = W(vm, f);
    if (auto* sister = sister_portal(world, self)) {
        const PortalAxes source(world.get_rot(self, "Rotation"));
        const PortalAxes destination(world.get_rot(sister, "Rotation"));
        value = destination.expand(source.project(value));
    }
    if (result) put_vec(result, value);
}

void n_TransformPortalHit(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    Vec3 value{};
    vm.get_struct(f, &value, sizeof value);
    vm.finish(f);
    World& world = W(vm, f);
    if (auto* sister = sister_portal(world, self)) {
        const PortalAxes source(world.get_rot(self, "Rotation"));
        const auto origin = world.get_vec(self, "Location");
        const auto pivot = world.get_vec(self, "PrePivot");
        const auto scale = portal_scale(world, self);
        const auto relative = source.project({value.x - origin.x, value.y - origin.y, value.z - origin.z});
        Vec3 local{-(relative.x / scale.x + pivot.x),
                   relative.y / scale.y + pivot.y, relative.z / scale.z + pivot.z};
        const PortalAxes destination(world.get_rot(sister, "Rotation"));
        const auto destination_origin = world.get_vec(sister, "Location");
        const auto destination_pivot = world.get_vec(sister, "PrePivot");
        const auto destination_scale = portal_scale(world, sister);
        const auto offset = destination.expand({(local.x - destination_pivot.x) * destination_scale.x,
                                                (local.y - destination_pivot.y) * destination_scale.y,
                                                (local.z - destination_pivot.z) * destination_scale.z});
        value = {destination_origin.x + offset.x, destination_origin.y + offset.y, destination_origin.z + offset.z};
    }
    if (result) put_vec(result, value);
}

// AActor Move (native 266, retail 0x82588738): GWorld->MoveActor(this, Delta,
// Rotation, 0, Hit), the same mover call moveSmooth makes. Without collision
// sweeps the live actor moves by the whole delta and the move succeeds.
void n_Move(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Vec3 delta{};
    vm.get_struct(f, &delta, sizeof delta);
    vm.finish(f);
    World& w = W(vm, f);
    if (!self || !w.is_live(self)) {
        if (r) put_bool(r, false);
        return;
    }
    Vec3 loc = w.get_vec(self, "Location");
    loc.x += delta.x;
    loc.y += delta.y;
    loc.z += delta.z;
    w.set_vec(self, "Location", loc);
    log_once(vm, "Engine.Actor.Move",
             "collision sweeps, base movement and component transforms are not simulated; "
             "Location moves by the whole delta");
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
    if (!actor_set_physics(w, self, physics)) return;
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

#ifdef AMR_HOST_NAVIGATION
void n_PlayerConsoleCommand(Vm& vm, Frame& f, Object*, uint8_t* r) {
    const std::string command = vm.get_str(f);
    (void)vm.get_bool(f);
    vm.finish(f);
    if (command != "trophy unlock=13" && command != "trophy unlock=14" &&
        command != "trophy unlock=15" && command != "trophy unlock=16")
        vm.fail(&f, "PlayerController.ConsoleCommand: unsupported command " + command);
    vm.log().push_back("Host trophy request: " + command);
    if (r) put_str(r, "");
}
#endif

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
// the camera blend. There is no camera or viewport, so only ViewTarget is kept.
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
             "no camera or viewport exists; ViewTarget is written and the blend is skipped");
}

// UPlayerController::HasClientLoadedCurrentWorld (SUB_82576E10): a local
// player on a listen server always has the current world loaded.
void n_HasClientLoadedCurrentWorld(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    if (r) put_bool(r, true);
}

// UUIInteraction::GetDataStoreClient (SUB_82510208): the game's UI data store.
// Scaleform and the UI interaction are not implemented, so there is none.
void n_GetDataStoreClient(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    log_once(vm, "Engine.UIInteraction.GetDataStoreClient",
             "Scaleform and the UI data store are not implemented; returning None");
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
// the Scaleform virtual (slot 300). Scaleform is not implemented, so no movie
// starts and the return is false.
void n_GFxMovieStart(Vm& vm, Frame& f, Object*, uint8_t* r) {
    bool paused = vm.get_bool(f);
    if (!vm.last_parm_given()) paused = false;
    vm.finish(f);
    (void)paused;
    log_once(vm, "GFxUI.GFxMovie.Start",
             "Scaleform is not implemented; no movie is loaded and Start returns false");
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

// UPrimitiveComponent::SetScale writes the scalar before deferring the
// transform update. The host reads the scalar directly as component state.
void n_SetScale(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const float scale = vm.get_float(f);
    vm.finish(f);
    auto& world = W(vm, f);
    if (self && world.get_float(self, "Scale") != scale)
        world.set_float(self, "Scale", scale);
}

void n_SetAbsolute(Vm& vm, Frame& f, Object* self, uint8_t*) {
    World& world = W(vm, f);
    constexpr const char* properties[] = {"AbsoluteTranslation", "AbsoluteRotation", "AbsoluteScale"};
    bool values[3];
    for (size_t i = 0; i < 3; ++i) {
        values[i] = vm.get_bool(f);
        if (!vm.last_parm_given()) values[i] = world.get_bool(self, properties[i]);
    }
    vm.finish(f);
    for (size_t i = 0; i < 3; ++i) world.set_bool(self, properties[i], values[i]);
    world.set_bool(self, "bNeedsUpdateTransform", true);
}

void n_SetDepthPriorityGroup(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const auto group = vm.get_byte(f);
    vm.finish(f);
    World& world = W(vm, f);
    if (world.get_byte(self, "DepthPriorityGroup") != group) {
        world.set_byte(self, "DepthPriorityGroup", group);
        world.set_bool(self, "bNeedsReattach", true);
    }
}

void n_SetParticleFov(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const float fov = vm.get_float(f);
    vm.finish(f);
    W(vm, f).set_float(self, "FOV", fov);
}

void n_PointLightSetTranslation(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Vec3 translation{};
    vm.get_struct(f, &translation, sizeof translation);
    vm.finish(f);
    World& world = W(vm, f);
    world.set_vec(self, "Translation", translation);
    world.set_bool(self, "bNeedsUpdateTransform", true);
}

void n_GetWeaponMesh(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    vm.finish(f);
    World& world = W(vm, f);
    Object* owner = world.get_byte(self, "WeaponPositionType") == 2
        ? world.get_object(self, "Instigator") : self;
    if (result) put_object(result, obj_ref(world, owner, "Mesh"));
}

void n_ExplosionLightSetTemplate(Vm& vm, Frame& f, Object* self, uint8_t*) {
    World& world = W(vm, f);
    const auto* function = vm.find_function(self, names().make("SetTemplate"), true);
    const auto* argument = function ? function->find_prop(names().make("Template")) : nullptr;
    auto* layout = prop_struct_type(argument);
    if (!layout) vm.fail(&f, "AliceExplosionLight.SetTemplate has no template layout");
    std::vector<uint8_t> value(size_t(layout->props_size), 0);
    vm.get_struct(f, value.data(), value.size());
    vm.finish(f);
    const auto copy = [&](const char* name) {
        const auto* source = layout->find_prop(names().make(name));
        const auto* dest = world.prop_of(self, name);
        if (!source || !dest || source->pk != dest->pk) return;
        const auto* input = value.data() + source->offset;
        auto* output = self->props + dest->offset;
        if (dest->pk == PropKind::Bool) bool_set(dest, output, bool_get(source, input));
        else prop_copy(dest, output, input);
    };
    copy("TimeShift");
    copy("HighDetailFrameTime");
    copy("bCheckFrameRate");
    if (const auto* shadows = layout->find_prop(names().make("CastShadows"))) {
        const bool cast = bool_get(shadows, value.data() + shadows->offset);
        for (const char* flag : {"CastShadows", "CastStaticShadows", "CastDynamicShadows",
                                 "bCastCompositeShadow"})
            world.set_bool(self, flag, cast);
    }
    if (!f.parm_buffer) struct_destroy(layout, value.data());
}

void n_ExplosionLightReset(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    World& world = W(vm, f);
    if (!world.get_bool(self, "bEnabled")) {
        world.set_bool(self, "bEnabled", true);
        world.set_bool(self, "bNeedsReattach", true);
    }
    set_int_on(self, "TimeShiftIndex", 0);
    world.set_float(self, "Lifetime", 0.f);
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
#ifdef AMR_HOST_NAVIGATION
    W(vm, f).set_skeletal_attachment(component, self);
#else
    if (component && component->props) {
        if (Property* p = class_prop(component, "AttachedToSkelComponent"))
            if (p->pk == PropKind::Component) std::memcpy(component->props + p->offset, &self, sizeof self);
    }
#endif
    log_once(vm, "Engine.SkeletalMeshComponent.AttachComponent",
             "skeletal meshes and bone attachment are not simulated; AttachedToSkelComponent is "
             "written and the attachment transform is dropped");
}

#ifdef AMR_HOST_NAVIGATION
void n_AttachComponentToSocket(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* component = vm.get_object(f);
    const Name socket = vm.get_name(f);
    vm.finish(f);
    if (!component || !component->props) return;
    auto* tree = animtree_runtime(W(vm, f), self);
    if (!tree || !tree->socket_transform(socket, 1, nullptr, nullptr)) return;
    W(vm, f).set_skeletal_attachment(component, self, socket);
}

void n_DetachSkeletalComponent(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* component = vm.get_object(f);
    vm.finish(f);
    W(vm, f).detach_skeletal_attachment(self, component);
}

#endif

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

bool trace_geometry(World& world, Object* source, CollisionHit* hit, const Vec3& start, const Vec3& end, const Vec3& extent,
                    const Object* only_component = nullptr, bool complex = false) {
    CollisionWorld* cw = collision_world();
    if (!cw) return false;
    const auto filter = only_component ? CollisionActorFilter{} : desired_volume_trace_filter(world, source);
    return cw->line_trace(start, end, extent, hit, only_component, -2.f, false, filter ? &filter : nullptr, complex);
}

void log_trace_gap(Vm& vm, const char* native) {
    if (collision_world())
        log_once(vm, native,
                 "traces hit the level's world geometry (BSP, brushes, placed meshes); Actor.Trace "
                 "adds the actors' cylinders/boxes only when bTraceActors is set, and decals, "
                 "terrain and complex collision are not traced");
    else
        log_once(vm, native, "no collision world is installed; every trace misses");
}

// Host-only record of Engine.Actor.Trace calls, for proving that a change to
// the trace path keeps every input and output bit. AMR_TRACE_RECORD names the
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
    const bool start_given = vm.last_parm_given();
    if (!start_given) start = W(vm, f).get_vec(self, "Location");
    bool trace_actors = vm.get_bool(f);
    const bool actors_given = vm.last_parm_given();
    if (!actors_given) trace_actors = false;
    Vec3 extent{};
    vm.get_struct(f, &extent, sizeof extent);
    uint8_t info_tmp[64] = {0};
    Property* info_prop = nullptr;
    uint8_t* info = vm.get_ref(f, info_tmp, &info_prop);
    int32_t extra = vm.get_int(f);
    if (!vm.last_parm_given()) extra = 0;
    vm.finish(f);
    constexpr int32_t kTraceFlagBullet = 1; // Engine.Actor.TRACEFLAG_Bullet
    const bool complex = (extra & kTraceFlagBullet) != 0;

    CollisionHit hit;
    bool found;
    bool from_actor = false;
    {
        perf::Zone z(perf::kTraceBody);
        found = trace_geometry(W(vm, f), self, &hit, start, end, extent, nullptr, complex);
    }
    if (trace_actors) {
        CollisionHit actor_hit;
        if (actor_trace(W(vm, f), self, start, end, extent, false, &actor_hit, complex) &&
            (!found || actor_hit.time <= hit.time)) {
            hit = actor_hit;
            found = true;
            from_actor = true;
        }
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
                          " given=%d%d loc=%zu norm=%zu info=%zu | out found=%d from_actors=%d"
                          " actor=%s time=%s loc=",
                     W(vm, f).frame(), caller.c_str(), function.c_str(), start_text.c_str(),
                     end_text.c_str(), extent_text.c_str(), trace_actors ? 1 : 0, extra,
                     start_given ? 1 : 0, actors_given ? 1 : 0, loc ? loc_n : 0, norm ? norm_n : 0,
                     info ? info_n : 0, found ? 1 : 0, from_actor ? 1 : 0, actor_path.c_str(),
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
    if (!vm.last_parm_given()) start = W(vm, f).get_vec(self, "Location");
    Vec3 extent{};
    vm.get_struct(f, &extent, sizeof extent);
    const bool bullet = vm.get_bool(f);
    vm.finish(f);
    CollisionHit hit;
    const bool blocked = trace_geometry(W(vm, f), self, &hit, start, end, extent, nullptr, bullet);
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
    if (!vm.last_parm_given()) start = W(vm, f).get_vec(self, "Location");
    Vec3 extent{};
    vm.get_struct(f, &extent, sizeof extent);
    uint8_t info_tmp[64] = {0};
    Property* info_prop = nullptr;
    uint8_t* info = vm.get_ref(f, info_tmp, &info_prop);
    const bool complex_collision = vm.get_bool(f);
    vm.finish(f);

    CollisionHit hit;
    // The target checks the supplied component, then calls its LineCheck
    // directly (SUB_826A7620, loc_826A7A08); None must not become a world trace.
    const bool found = component && trace_geometry(W(vm, f), self, &hit, start, end, extent, component, complex_collision);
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
// touch pass uses (cylinders/boxes/bounds); placed static meshes are reported
// by the world trace instead.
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
    if (!vm.last_parm_given()) start = w.get_vec(self, "Location");
    Vec3 extent{};
    vm.get_struct(f, &extent, sizeof extent);
    uint8_t info_tmp[64] = {0};
    Property* info_prop = nullptr;
    uint8_t* info = vm.get_ref(f, info_tmp, &info_prop);
    int32_t extra = vm.get_int(f);
    if (!vm.last_parm_given()) extra = 0;
    vm.finish(f);
    (void)extra;
    Class* base = base_obj && base_obj->kind == ObjKind::Class ? static_cast<Class*>(base_obj) : nullptr;
    const std::vector<CollisionHit> hits = actor_trace_hits(w, self, start, end, extent, false);
    size_t next = 0;
    vm.iterate(f, [&]() -> bool {
        while (next < hits.size()) {
            const CollisionHit& h = hits[next++];
            if (base && !(h.actor && h.actor->is_a(base))) continue;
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
        return false;
    });
    log_once(vm, "Engine.Actor.TraceActors",
             "actor traces use the actors' cylinders/boxes; placed static mesh geometry is reported "
             "by the world trace");
}

float distance_squared(Vec3 a, Vec3 b) {
    const Vec3 delta{a.x - b.x, a.y - b.y, a.z - b.z};
    return delta.x * delta.x + delta.y * delta.y + delta.z * delta.z;
}

bool record_pawn_noise(World& world, Object* pawn, Vec3 location, float loudness) {
    struct NoiseSlot {
        const char* time;
        const char* position;
        const char* loudness;
    };
    constexpr NoiseSlot slots[] = {
        {"noise1time", "noise1spot", "noise1loudness"},
        {"noise2time", "noise2spot", "noise2loudness"},
    };
    const float now = float(world.time());
    constexpr float max_overlap = .2f;
    constexpr float min_overlap = .18f;
    constexpr float nearby_squared = 50.f * 50.f;
    float time[2], old_loudness[2];
    bool nearby[2];
    for (size_t i = 0; i < 2; ++i) {
        time[i] = world.get_float(pawn, slots[i].time);
        old_loudness[i] = world.get_float(pawn, slots[i].loudness);
        nearby[i] = distance_squared(location, world.get_vec(pawn, slots[i].position)) < nearby_squared;
        if (time[i] > now - max_overlap && nearby[i] && old_loudness[i] >= .9f * loudness)
            return false;
    }
    const NoiseSlot* selected = nullptr;
    if (time[0] < now - min_overlap) selected = &slots[0];
    else if (time[1] < now - min_overlap) selected = &slots[1];
    else if ((nearby[0] && old_loudness[0] <= loudness) || old_loudness[1] <= loudness)
        selected = &slots[0];

    if (selected) {
        world.set_float(pawn, selected->time, now);
        world.set_vec(pawn, selected->position, location);
        world.set_float(pawn, selected->loudness, loudness);
    }
    return true;
}

bool hears_noise(World& world, Object* listener, Vec3 noise, float loudness) {
    const Vec3 location = world.get_vec(listener, "Location");
    const float distance = distance_squared(location, noise);
    const float threshold = world.get_float(listener, "HearingThreshold");
    const float perceived = loudness * threshold * threshold *
                            std::max(0.f, 1.f + world.get_float(listener, "Alertness"));
    if (perceived < distance) return false;
    if (!world.get_bool(listener, "bLOSHearing")) return true;
    if (world.get_bool(listener, "bMuffledHearing") && perceived > 4.f * distance) return true;
    auto* geometry = collision_world();
    if (!geometry) return true;
    // Stock TRACE_Level contains the BSP. Its cooked triangles are owned
    // by the level object, independently of placed actor collision.
    auto* level_class = world.linker().find_class("Engine.Level");
    const CollisionActorFilter bsp = [level_class](const Object* actor) {
        return actor && actor->is_a(level_class);
    };
    const Vec3 eye{location.x, location.y, location.z + world.get_float(listener, "BaseEyeHeight")};
    CollisionHit hit;
    return !geometry->line_trace(eye, noise, {}, &hit, nullptr, -2.f, false, &bsp);
}

// AActor::MakeNoise uses the instigating pawn's sound history. Each eligible
// controller still receives the original NoiseMaker, type and damped level.
void n_MakeNoise(Vm& vm, Frame& f, Object* self, uint8_t*) {
    float loudness = vm.get_float(f);
    const Name type = vm.get_name(f);
    vm.finish(f);
    World& world = W(vm, f);
    auto* info = world.world_info();
    constexpr uint8_t client = 3;
    if (world.get_byte(info, "NetMode") == client || world.get_bool(info, "bPlayersOnly")) return;
    auto* instigator = world.get_object(self, "Instigator");
    if (!instigator || !world.get_object(instigator, "Controller")) return;
    if (self == instigator || world.get_object(self, "Owner") == instigator)
        if (auto* source = world.get_object(instigator, "Instigator"))
            loudness *= world.get_float(source, "SoundDampening");

    const auto location = world.get_vec(self, "Location");
    if (!record_pawn_noise(world, instigator, location, loudness)) return;

    auto* controller_class = vm.linker().find_class("Engine.Controller");
    auto* player_class = vm.linker().find_class("Engine.PlayerController");
    if (!controller_class) return;
    const Name event = names().make("HearNoise");
    std::vector<Object*> listeners;
    size_t cursor = 0;
    while (auto* controller = world.next_actor_of_class(controller_class, &cursor))
        if (!controller->is_a(player_class)) listeners.push_back(controller);

    for (auto* controller : listeners) {
        if (!world.is_live(controller) || !vm.is_event_probed(controller, event)) continue;
        auto* listener = world.get_object(controller, "Pawn");
        if (!listener || listener == instigator || !hears_noise(world, listener, location, loudness)) continue;
        world.event_parms(controller, "HearNoise", [&](Function* fn, uint8_t* parms) {
            if (const auto* p = fn->find_prop(names().make("Loudness"))) put_float(parms + p->offset, loudness);
            if (const auto* p = fn->find_prop(names().make("NoiseMaker"))) put_object(parms + p->offset, self);
            if (const auto* p = fn->find_prop(names().make("NoiseType"))) put_name(parms + p->offset, type);
        });
    }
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
             "skeletal animation is not simulated; ParentAnimComponent is written");
}

// UPlayerController::GetPlayerNetworkAddress: the local player's address. There
// is no net driver; the loopback address is what a local listen server has.
void n_GetPlayerNetworkAddress(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    if (r) put_str(r, "127.0.0.1:0");
}

// UGFxMovie::Advance: advances the Scaleform movie clock. Scaleform is absent.
void n_GFxMovieAdvance(Vm& vm, Frame& f, Object*, uint8_t* r) {
    float time = vm.get_float(f);
    vm.finish(f);
    (void)r;
    (void)time;
    log_once(vm, "GFxUI.GFxMovie.Advance",
             "Scaleform is not implemented; the movie clock does not advance");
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
    const Kismet* kismet = kismet_instance();
    if (r) put_object(r, kismet && vm.world ? kismet->game_sequence(vm.world->world_info()) : nullptr);
}

// UGFxMovie::SetFocus: gives keyboard focus to the movie. Scaleform is absent.
void n_GFxMovieSetFocus(Vm& vm, Frame& f, Object*, uint8_t* r) {
    bool capture = vm.get_bool(f);
    bool focus = vm.get_bool(f);
    if (!vm.last_parm_given()) focus = true;
    vm.finish(f);
    (void)r;
    (void)capture;
    (void)focus;
    log_once(vm, "GFxUI.GFxMovie.SetFocus",
             "Scaleform is not implemented; the movie cannot take focus");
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
             "level streaming is not implemented; the client streaming status is ignored");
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
             "level streaming is not implemented; there is nothing to flush");
}

// AActor::DetachComponent (SUB_8258A660): removes ExComponent from the actor's
// Components array and, when it was there, runs UActorComponent's detach, which
// clears Owner and bAttached. The engine also notifies the texture streamer.
void n_DetachComponent(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* component = vm.get_object(f);
    vm.finish(f);
    (void)r;
    if (!component) return;
    W(vm, f).detach_component(self, component);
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

// UParticleSystemComponent::KillParticlesForced (SUB_824FF798): walks the
// EmitterInstances slots in ascending order, skips null slots and calls each
// instance's force-kill method with argument 0. AMR creates no emitter
// instance before the ARCH7 particle runtime, so every slot it can meet is
// empty and the walk kills nothing. No completion event follows from here.
void n_ParticleKillParticlesForced(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    int32_t live = 0;
    for_each_emitter_instance_slot(self, [&](int32_t, uint32_t, int32_t) { ++live; });
    if (live)
        log_once(vm, "Engine.ParticleSystemComponent.KillParticlesForced.instances",
                 "a non-null emitter instance slot has no host instance to force-kill");
    log_once(vm, "Engine.ParticleSystemComponent.KillParticlesForced",
             "particle instances are absent until the ARCH7 particle runtime; the "
             "EmitterInstances walk finds no instance to force-kill");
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

void set_particle_parameter(World& world, Object* component, Name name, uint8_t type,
                            const char* field, const void* value, size_t size) {
    if (name.none()) return;
    auto* property = world.prop_of(component, "InstanceParameters");
    auto* inner = prop_inner(property);
    auto* layout = prop_struct_type(inner);
    if (!layout || !component->props) return;
    const auto* key = layout->find_prop(names().make("Name"));
    const auto* kind = layout->find_prop(names().make("ParamType"));
    const auto* payload = layout->find_prop(names().make(field));
    if (!key || !kind || !payload || size != size_t(payload->elem_size)) return;
    auto& rows = *reinterpret_cast<ScriptArray*>(component->props + property->offset);
    const auto stride = prop_element_stride(inner);
    int32_t index = 0;
    for (; index < rows.num; ++index) {
        const auto* row = static_cast<const uint8_t*>(rows.data) + size_t(index) * stride;
        Name existing;
        std::memcpy(&existing, row + key->offset, sizeof existing);
        if (existing == name && row[kind->offset] == type) break;
    }
    if (index == rows.num) array_resize(rows, index + 1, stride);
    auto* row = static_cast<uint8_t*>(rows.data) + size_t(index) * stride;
    std::memcpy(row + key->offset, &name, sizeof name);
    row[kind->offset] = type;
    std::memcpy(row + payload->offset, value, size);
}

void n_ParticleSetVector(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const auto name = vm.get_name(f);
    Vec3 value{};
    vm.get_struct(f, &value, sizeof value);
    vm.finish(f);
    constexpr uint8_t vector_parameter = 2;
    set_particle_parameter(W(vm, f), self, name, vector_parameter, "Vector", &value, sizeof value);
}

void n_ParticleSetColor(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const auto name = vm.get_name(f);
    uint8_t value[4]{};
    vm.get_struct(f, value, sizeof value);
    vm.finish(f);
    constexpr uint8_t color_parameter = 3;
    set_particle_parameter(W(vm, f), self, name, color_parameter, "Color", value, sizeof value);
}

void n_ParticleSetLod(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const int32_t requested = vm.get_int(f);
    vm.finish(f);
    World& world = W(vm, f);
    Object* particle = world.get_object(self, "Template");
    const auto* distances = world.prop_of(particle, "LODDistances");
    const auto* level = world.prop_of(self, "LODLevel");
    if (!distances || !level || level->pk != PropKind::Int) return;
    const auto& lods = *reinterpret_cast<const ScriptArray*>(particle->props + distances->offset);
    if (lods.num <= 0) return;
    const int32_t selected = std::clamp(requested, 0, lods.num - 1);
    auto* storage = self->props + level->offset;
    int32_t current = 0;
    std::memcpy(&current, storage, sizeof current);
    if (selected != current) {
        put_int(storage, selected);
        world.set_bool(self, "bRecacheViewRelevance", true);
    }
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

#ifdef AMR_HOST_NAVIGATION
void n_PrimitiveForceTranslucency(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const bool enabled = vm.get_bool(f);
    const float alpha = vm.get_float(f);
    const float blend_time = vm.get_float(f);
    const int32_t sort_priority = vm.get_int(f);
    const bool camera = vm.get_bool(f);
    vm.finish(f);
    const bool accepted = primitive_enable_force_translucency(W(vm, f), self, enabled, alpha, blend_time,
                                                              sort_priority, camera);
    if (r) put_bool(r, accepted);
}

void n_InitRBPhys(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    World& w = W(vm, f);
    Object* owner = w.get_object(self, "Owner");
    if (!owner || !w.get_bool(self, "bAttached")) return;
    if (w.get_byte(owner, "Physics") == 10)
        vm.fail(&f, "InitRBPhys: a dynamic rigid body requires a host physics scene");
    w.note_once("InitRBPhys: host has no rigid-body scene for fixed component bodies");
}

void n_StopAllConfigAnim(Vm& vm, Frame& f, Object* self, uint8_t*) {
    (void)vm.get_float(f);
    (void)vm.get_bool(f);
    (void)vm.get_bool(f);
    (void)vm.get_bool(f);
    vm.finish(f);
    auto* tree = animtree_runtime_for_object(W(vm, f), self);
    if (!tree) return;
    for (Object* node : tree->nodes())
        if (Object* sequence = tree->custom_sequence(node);
            sequence && W(vm, f).get_bool(sequence, "bPlaying"))
            vm.fail(&f, "StopAllConfigAnim: active configured animation callbacks are not implemented");
}

void n_SetPhysicsAsset(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* asset = vm.get_object(f);
    (void)vm.get_bool(f);
    vm.finish(f);
    World& w = W(vm, f);
    if (w.get_object(self, "PhysicsAssetInstance"))
        vm.fail(&f, "SetPhysicsAsset: replacing live articulated bodies is not implemented");
    w.set_object(self, "PhysicsAsset", asset);
}
#endif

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
             "mesh assets are not loaded; StaticMesh is written and the collision/physics bodies "
             "are not rebuilt");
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
             "materials are not rendered and the parameter set is native-only here; the scalar "
             "parameter is dropped");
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
             "the material graph is not evaluated; a material has no parameter set, so the "
             "lookup reports false");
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
             "materials are not rendered and the parameter set is native-only here; the vector "
             "parameter is dropped");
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
             "materials are not rendered and the parameter set is native-only here; the texture "
             "parameter is dropped");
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
             "materials are not rendered; Parent is written and the instance's parameter cache is "
             "not rebuilt");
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
        array_add(self, "Components", component);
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
             "animation is not simulated; AnimTreeTemplate is written and the tree is not evaluated");
}

// AActor::EnableForceTranslucency: stores the translucency override on the
// actor. Nothing renders, so the material cannot be faded.
void n_EnableForceTranslucency(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    bool enable = vm.get_bool(f);
    float alpha = vm.get_float(f);
    float blend = vm.get_float(f);
    int32_t sort = vm.get_int(f);
    if (!vm.last_parm_given()) sort = 0;
    bool camera = vm.get_bool(f);
    if (!vm.last_parm_given()) camera = true;
    vm.finish(f);
    (void)r;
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
             "nothing renders; the translucency flags are written but no material fades");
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
             "nothing renders; Material is stored in the Materials array only");
}

void n_AutoSetMaterials(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const bool ignore_user = vm.get_bool(f);
    vm.finish(f);
    World& w = W(vm, f);
    const Property* components = class_prop(self, "Components");
    const auto* entries = components && self->props
        ? reinterpret_cast<const ScriptArray*>(self->props + components->offset) : nullptr;
    if (!entries || !entries->data) return;
    Class* skel_component = w.linker().find_class("Engine.SkeletalMeshComponent");
    for (int32_t i = 0; i < entries->num; ++i) {
        Object* component = static_cast<Object* const*>(entries->data)[i];
        if (!component || !component->props || !component->is_a(skel_component)) continue;
        const Property* live = class_prop(component, "Materials");
        const Property* original = class_prop(component, "OriginalMaterials");
        if (!live || !original) continue;
        uint8_t* snapshot = component->props + original->offset;
        prop_destroy(original, snapshot);
        uint8_t* overrides = component->props + live->offset;
        if (reinterpret_cast<ScriptArray*>(overrides)->num > 0 && !ignore_user) {
            prop_copy(original, snapshot, overrides);
        } else if (Object* mesh = w.get_object(component, "SkeletalMesh"); mesh && mesh->props) {
            const Property* authored = class_prop(mesh, "Materials");
            if (!authored) continue;
            const uint8_t* defaults = mesh->props + authored->offset;
            // MeshComponent.SetMaterial's current host effect is the slot write.
            prop_copy(live, overrides, defaults);
            prop_copy(original, snapshot, overrides);
        }
    }
}

void n_GetAliceKeys(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    // The cooked wrapper passes type before group.
    const int type = vm.get_byte(f);
    const int group = vm.get_byte(f);
    vm.finish(f);
    const Property* keys = class_prop(self, "AliceKeys");
    const int index = 33 * type + group;
    if (!keys || !self->props || index >= keys->array_dim)
        vm.fail(&f, "AliceGameEngine.GetAliceKeys: binding index outside the cooked table");
    if (r) std::memcpy(r, self->props + keys->offset + index * keys->elem_size, sizeof(Name));
}

void n_GetAliceKeyIndex(Vm& vm, Frame& f, Object*, uint8_t* r) {
    const int32_t index = vm.get_int(f);
    uint8_t type_scratch = 0, group_scratch = 0;
    uint8_t* type = vm.get_ref(f, &type_scratch);
    uint8_t* group = vm.get_ref(f, &group_scratch);
    vm.finish(f);
    if (index < 66) {
        *group = static_cast<uint8_t>(index % 33);
        *type = static_cast<uint8_t>(index / 33);
    }
    if (r) put_bool(r, index < 66);
}

#ifdef AMR_HOST_NAVIGATION
const Package* dress_package(Linker& linker, const std::string& name) {
    for (const auto& pkg : linker.packages()) if (pkg->name() == name) return pkg.get();
    return nullptr;
}

bool dress_file_available(Linker& linker, const std::string& name) {
    for (const auto& pkg : linker.packages()) {
        const std::string& source = pkg->source_path();
        const size_t slash = source.find_last_of("/\\");
        if (slash == std::string::npos) continue;
        if (auto* file = std::fopen((source.substr(0, slash + 1) + name + ".upk").c_str(), "rb")) {
            std::fclose(file);
            return true;
        }
        // Play assets live in the same directory as the startup packages.
        break;
    }
    return false;
}

bool apply_wonderland_dress(World& w, Object* self, uint8_t dress, const char* outfit,
                            const Package* package, Object* controller, Object* movie) {
    const Property* base = w.prop_of(self, "DefaultDress");
    const Struct* type = base ? prop_struct_type(base) : nullptr;
    if (!type || !self->props) return false;
    std::vector<uint8_t> record(size_t(type->props_size), 0);
    if (!outfit) {
        std::memcpy(record.data(), self->props + base->offset, record.size());
    } else {
        if (!package) return false;
        const std::string stem = std::string("SK_Alice_") + outfit;
        const char* fields[] = {"SkelMesh", "Bow", "Ribbon", "Skirt", "Ear"};
        const std::string asset_names[] = {stem, stem + "_Bow", stem + "_Ribbon", stem + "_Skirt", stem + "_Ear"};
        Class* mesh = w.linker().find_class("Engine.SkeletalMesh");
        for (size_t i = 0; i < package->exports().size(); ++i) {
            const auto& exp = package->exports()[i];
            Object* asset = w.linker().resolve(package, int32_t(i + 1));
            if (!asset || !asset->is_a(mesh)) continue;
            const std::string name = names().str(exp.name);
            for (size_t part = 0; part < std::size(fields); ++part)
                if (name == asset_names[part])
                    if (Property* p = type->find_prop(names().make(fields[part])))
                        std::memcpy(record.data() + p->offset, &asset, sizeof asset);
        }
        Object* body = nullptr;
        if (Property* p = type->find_prop(names().make("SkelMesh")))
            std::memcpy(&body, record.data() + p->offset, sizeof body);
        if (!body) return false;
    }
    if (!w.event_parms(self, "SetWonderlandDress", [&](Function* fn, uint8_t* parms) {
        if (Property* p = fn->find_prop(names().make("NewDress")))
            std::memcpy(parms + p->offset, record.data(), record.size());
    })) return false;
    w.set_byte(self, "CurWonderlandDress", dress);
    w.set_byte(self, "PendingWonderlandDress", 12);
    w.set_byte(self, "AliceDressLoadStep", 0);
    w.set_object(self, "pAliceDressLoadingGFXMovieCallBack", nullptr);
    if (movie) w.event(controller, "SetCurAliceDressFinished", fill_first_object_parm, &movie);
    return true;
}

void n_LoadWonderlandDressPackage(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const uint8_t dress = vm.get_byte(f);
    const bool blocking = vm.get_bool(f);
    Object* movie = vm.get_object(f);
    vm.finish(f);
    World& w = W(vm, f);
    if (r) put_int(r, -1);
    if (w.get_byte(self, "AliceDressLoadStep") != 0) return;
    w.set_byte(self, "PendingWonderlandDress", dress);
    static constexpr const char* outfits[] = {nullptr, "Hatter", "Water", "Oriental", "Queen",
        "Doll", "Caterpillar", "Cheshire", "Chess", "QFlesh", "WRabbit", "MadHatter"};
    const char* outfit = dress < std::size(outfits) ? outfits[dress] : nullptr;
    const std::string name = outfit ? std::string("CH_Alice_") + outfit + "_SF" : std::string{};
    const Package* pkg = outfit ? dress_package(w.linker(), name) : nullptr;
    Object* controller = w.get_object(self, "Controller");
    if (outfit && !pkg) {
        if (!dress_file_available(w.linker(), name)) return;
        Streaming* streaming = streaming_instance();
        if (!streaming) vm.fail(&f, "AlicePawn.LoadWonderlandDressPackage: no host package streamer");
        if (!blocking) {
            if (!streaming->queue_asset_package(name, [&w, self, dress, outfit, name, controller](bool loaded) {
                const auto& actors = w.actors();
                if (std::find(actors.begin(), actors.end(), self) == actors.end() || !w.is_live(self)) return;
                Object* callback = w.get_object(self, "pAliceDressLoadingGFXMovieCallBack");
                if (loaded && apply_wonderland_dress(w, self, dress, outfit, dress_package(w.linker(), name),
                                                     controller, callback)) return;
                w.set_byte(self, "AliceDressLoadStep", 0);
                w.set_object(self, "pAliceDressLoadingGFXMovieCallBack", nullptr);
            })) return;
            w.set_byte(self, "AliceDressLoadStep", 1);
            w.set_object(self, "pAliceDressLoadingGFXMovieCallBack", movie);
            if (r) put_int(r, 0);
            return;
        }
        if (!streaming->load_asset_package(name)) return;
        pkg = dress_package(w.linker(), name);
    }
    if (apply_wonderland_dress(w, self, dress, outfit, pkg, controller, movie) && r) put_int(r, 1);
}
#endif

// Camera preset getters: zero the out struct and report false; there is no
// camera preset state without cameras.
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
             "cameras are not simulated; returning false and an empty preset");
    if (r) put_bool(r, false);
}
void n_GetPreviousAbilityCamera(Vm& vm, Frame& f, Object*, uint8_t* r) {
    zero_out_struct(vm, f);
    log_once(vm, "AliceGame.AlicePawn.GetPreviousAbilityCamera",
             "cameras are not simulated; returning false and an empty preset");
    if (r) put_bool(r, false);
}
void n_GetCurCameraPreset(Vm& vm, Frame& f, Object*, uint8_t* r) {
    zero_out_struct(vm, f);
    log_once(vm, "AliceGame.AlicePawn.GetCurCameraPreset",
             "cameras are not simulated; returning false and an empty preset");
    if (r) put_bool(r, false);
}
void n_GetActiveCameraPreset(Vm& vm, Frame& f, Object*, uint8_t* r) {
    (void)vm.get_int(f);  // index
    zero_out_struct(vm, f);
    log_once(vm, "AliceGame.AlicePawn.GetActiveCameraPreset",
             "cameras are not simulated; returning false and an empty preset");
    if (r) put_bool(r, false);
}
void n_GetActiveCameraPresetNum(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    log_once(vm, "AliceGame.AlicePawn.GetActiveCameraPresetNum",
             "cameras are not simulated; there are no active presets");
    if (r) put_int(r, 0);
}
void n_SetCurCameraPreset(Vm& vm, Frame& f, Object*, uint8_t* r) {
    zero_out_struct(vm, f);
    (void)r;
    log_once(vm, "AliceGame.AlicePawn.SetCurCameraPreset",
             "cameras are not simulated; the preset is dropped");
}
void n_SetCurCameraPresetNull(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    (void)r;
    log_once(vm, "AliceGame.AlicePawn.SetCurCameraPresetNull",
             "cameras are not simulated; there is no preset to clear");
}

// AAlicePawn::SetCurAbilityCamera / SetCurAbilityCameraNull: copy the current
// ability camera preset out, or clear it. Cameras and presets are not simulated.
void n_SetCurAbilityCamera(Vm& vm, Frame& f, Object*, uint8_t* r) {
    uint8_t temp[256] = {0};
    Property* out_prop = nullptr;
    uint8_t* out = vm.get_ref(f, temp, &out_prop);
    vm.finish(f);
    (void)r;
    if (out) std::memset(out, 0, size_t(out_prop ? out_prop->size() : 0));
    log_once(vm, "AliceGame.AlicePawn.SetCurAbilityCamera",
             "cameras are not simulated; the ability camera preset is empty");
}
void n_SetCurAbilityCameraNull(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    (void)r;
    log_once(vm, "AliceGame.AlicePawn.SetCurAbilityCameraNull",
             "cameras are not simulated; there is no ability camera to clear");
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
    if (self) set_bool_on(self, "bMorphing", true);
    log_once(vm, "AliceGame.MorphSkeletalMeshActor.InitDuplicatedMaterial",
             "materials are not instantiated; the morph actor keeps one material set for all "
             "ticks and bMorphing is set");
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
             "Kismet events are not simulated; the pawn is not attached to any event");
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
             "animation is not simulated; the animation tree has no nodes to visit");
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
void reset_attack_actor_info(Object* self) {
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

void n_AttackActorInfoReset(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    reset_attack_actor_info(self);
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
             "checkpoint saving is not implemented; the actor is not recorded");
}

// AController::SetFocalPoint(FP, bOffsetFromBase): FocalPosition.Set(base, FP)
// with the pawn's Base when bOffsetFromBase. FBasedPosition::Set clears the
// position for a nearly-zero vector; a static or missing base stores the
// world position; a movable base stores FP in the base's rotation frame and
// caches the base transform.
void n_SetFocalPoint(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Vec3 fp{0, 0, 0};
    vm.get_struct(f, &fp, sizeof fp);
    const bool offset_from_base = vm.get_bool(f);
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
             "checkpoint registration is not persisted; the changed actor is not recorded");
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
             "checkpoint registration is not persisted; the actor is not unregistered");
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

// UEngine::GetAudioDevice (SUB_825A8F00): GEngine->GetAudioDevice(), which is
// null when there is no audio device. The host audio runtime
// (src/core/audio_runtime) is the device's provider, so while it exists the
// engine has a live device: one Engine.AudioDevice object, created on first
// use and owned by the VM that registered the audio runtime.
void n_GetAudioDevice(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    Object* dev = nullptr;
    if (AudioRuntime* a = audio_instance(vm)) {
        dev = a->device_object();
        if (!dev) {
            Class* cls = vm.linker().find_class("Engine.AudioDevice");
            if (cls && !cls->intrinsic) {
                dev = vm.new_object(cls, nullptr, names().make("AudioDevice"));
                if (dev) a->set_device_object(dev);
            }
        }
    }
    if (r) put_object(r, dev);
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

#ifdef AMR_HOST_NAVIGATION
void n_DetectAABBHitGround(Vm& vm, Frame& f, Object* asset, uint8_t* result) {
    Object* material_scratch = nullptr;
    Vec3 position_scratch{};
    auto* material_out = vm.get_ref(f, reinterpret_cast<uint8_t*>(&material_scratch));
    auto* location_out = vm.get_ref(f, reinterpret_cast<uint8_t*>(&position_scratch));
    Object* mesh = vm.get_object(f);
    Vec3 ground{}, extent{};
    vm.get_struct(f, &ground, sizeof ground);
    vm.get_struct(f, &extent, sizeof extent);
    const bool debug = vm.get_bool(f) && vm.last_parm_given();
    vm.finish(f);
    if (!mesh || !mesh->props) {
        if (result) put_bool(result, false);
        return;
    }

    World& world = W(vm, f);
    const auto body = physics_asset_pose_bounds(world, mesh, asset);
    const Vec3 low{ground.x - extent.x, ground.y - extent.y, ground.z - extent.z};
    const Vec3 high{ground.x + extent.x, ground.y + extent.y, ground.z + extent.z};
    if (debug) {
        auto box = [](Vec3 min, Vec3 max) {
            const auto point = [](Vec3 v) {
                return std::to_string(v.x) + "," + std::to_string(v.y) + "," + std::to_string(v.z);
            };
            return "[" + point(min) + " -> " + point(max) + "]";
        };
        vm.log().push_back("DetectAABBHitGround ragdoll " + box(body.min, body.max) + " ground " + box(low, high));
    }
    const bool hit = body.min.x <= high.x && low.x <= body.max.x &&
                     body.min.y <= high.y && low.y <= body.max.y &&
                     body.min.z <= high.z && low.z <= body.max.z;
    if (hit) {
        const Vec3 location{(body.min.x + body.max.x) * .5f,
                            (body.min.y + body.max.y) * .5f, high.z};
        std::memcpy(location_out, &location, sizeof location);
        if (Object* material = physics_asset_first_body_material(asset))
            std::memcpy(material_out, &material, sizeof material);
    }
    if (result) put_bool(result, hit);
}

Object* current_attack_target_actor(World& w, Object* self) {
    auto* controller = w.get_object(self, "Controller");
    Object* target = nullptr;
    if (controller && controller->is_a(w.linker().find_class("AliceGame.AlicePlayerController"))) {
        const bool locked = w.get_bool(controller, "bTargetingModeActive");
        target = w.get_object(controller, locked ? "TargetingActor" : "PreTargetingActor");
        if (target && target->is_a(w.linker().find_class("AliceGame.AliceGameKynapsePawn"))) {
            Property* lane = w.prop_of(controller, locked ? "TargetNPCSocket" : "PreTargetNPCSocket");
            Struct* type = lane ? prop_struct_type(lane) : nullptr;
            if (Property* pawn = type ? type->find_prop(names().make("Pawn")) : nullptr) {
                Object* alternate = nullptr;
                std::memcpy(&alternate, controller->props + lane->offset + pawn->offset, sizeof alternate);
                if (alternate) target = alternate;
            }
        }
    }
    return target;
}

void n_GetCurrentAttackTargetActor(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    if (r) put_object(r, current_attack_target_actor(W(vm, f), self));
}

void n_IsShieldBlocking(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    if (r) put_bool(r, W(vm, f).get_bool(self, "bInShield"));
}

void n_ActivateShieldBlocking(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const bool active = vm.get_bool(f);
    vm.finish(f);
    W(vm, f).set_bool(self, "bInShield", active);
}

void n_EnableAirControl(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const bool enabled = vm.get_bool(f);
    vm.finish(f);
    World& w = W(vm, f);
    if (!enabled) w.set_float(self, "OldAirControl", w.get_float(self, "AirControl"));
    w.set_float(self, "AirControl", enabled ? w.get_float(self, "OldAirControl") : 0.f);
}

void n_EnableTranslateIK(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const bool enabled = vm.get_bool(f);
    vm.finish(f);
    W(vm, f).set_bool(self, "bUseTranslateIK", enabled);
}

// GameBreakableActor's authored DamageTypes array is an exact class
// allowlist. Visibility and break-step selection stay in TakeDamage.
void n_IsValidBreakableDamageType(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    Object* damage_type = vm.get_object(f);
    vm.finish(f);
    World& world = W(vm, f);
    Property* property = world.prop_of(self, "DamageTypes");
    Property* inner = prop_inner(property);
    if (!self || !self->props || !inner || inner->pk != PropKind::Class)
        vm.fail(&f, "missing GameBreakableActor.DamageTypes class array");
    const auto& types = *reinterpret_cast<const ScriptArray*>(self->props + property->offset);
    const auto* entries = static_cast<const uint8_t*>(types.data);
    const size_t stride = prop_element_stride(inner);
    bool accepted = types.num == 0;
    for (int32_t i = 0; i < types.num && !accepted; ++i) {
        Object* entry = nullptr;
        std::memcpy(&entry, entries + size_t(i) * stride, sizeof entry);
        accepted = entry == damage_type;
    }
    if (result) put_bool(result, accepted);
}

void n_EnableKynapsePawnPhysicalAssetCollision(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    World& world = W(vm, f);
    world.set_bool(obj_ref(world, self, "CylinderComponent"), "BlockActors", false);
    world.set_bool(obj_ref(world, self, "Mesh"), "BlockNonZeroExtent", true);
}

void n_EnableAliceCollision(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const bool enable = vm.get_bool(f);
    vm.finish(f);
    World& w = W(vm, f);
    Object* controller = w.get_object(self, "Controller");
    const bool suppressed = controller && controller->is_a(w.linker().find_class("Engine.PlayerController")) &&
                            w.get_bool(controller, "bCheatFlying");
    const bool block = enable && !suppressed;
    w.set_byte(self, "CollisionType", block ? 2 : 4);
    w.set_byte(self, "ReplicatedCollisionType", block ? 2 : 4);
    w.set_bool(self, "bNetDirty", true);
    if (Object* component = obj_ref(w, self, "CollisionComponent")) {
        // Both profiles participate in overlap queries. TouchAll does not block actors.
        w.set_bool(self, "bCollideActors", true);
        w.set_bool(self, "bBlockActors", block);
        w.set_bool(self, "BlockRigidBody", block);
        w.set_bool(component, "CollideActors", true);
        w.set_bool(component, "BlockActors", block);
        w.set_bool(component, "BlockRigidBody", block);
        w.set_bool(component, "BlockZeroExtent", true);
        w.set_bool(component, "BlockNonZeroExtent", true);
    }
    w.set_bool(self, "bCollideWorld", block);
}

void n_CanUnShrinking(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    World& w = W(vm, f);
    Object* cylinder = obj_ref(w, self, "CylinderComponent");
    Class* pawn_class = w.linker().find_class("Engine.Pawn");
    Object* archetype = self->archetype;
    if (!archetype || !archetype->is_a(pawn_class))
        archetype = w.get_bool(w.world_info(), "bBegunPlay") ? self->cls->cdo : self;
    if (!cylinder || !obj_ref(w, archetype, "CylinderComponent")) {
        if (r) put_bool(r, true);
        return;
    }
    float offset = 0.f;
    w.event_parms(self, "GetUnshrinkBaseOffsetZ", {}, [&](Function* fn, const uint8_t* parms) {
        if (fn->return_prop) std::memcpy(&offset, parms + fn->return_prop->offset, sizeof offset);
    });
    const float radius = w.get_float(self, "UnshrinkRadius");
    const float height = w.get_float(self, "UnshrinkHeight");
    Vec3 location = w.get_vec(self, "Location");
    location.z += height - w.get_float(cylinder, "CollisionHeight") + offset;
    const ActorShape candidate{ActorShape::Kind::Cylinder, location, {radius, radius, height}, cylinder};
    Object* controller = w.get_object(self, "Controller");
    Object* base = w.get_object(self, "Base");
    auto test_hit = [&](Object* actor, Object* component) {
        bool blocked = false;
        if (actor && actor == base) {
            Object* mesh_component = obj_ref(w, actor, "Mesh");
            if (!mesh_component) mesh_component = component;
            Object* mesh = w.get_object(mesh_component, "SkeletalMesh");
            if (!mesh) mesh = w.get_object(mesh_component, "StaticMesh");
            const std::string mesh_name = mesh ? names().str(mesh->name) : std::string{};
            if (mesh_name.find("KeyHole") != std::string::npos) return false;
            blocked = mesh_name.find("JellyfishPlatA") != std::string::npos;
            if (!blocked && double(w.get_vec(self, "Floor").z) > 0.8) return false;
        }
        bool collides = false;
        w.event_parms(controller, "shouldAliceCollide", [&](Function* fn, uint8_t* parms) {
            if (Property* p = fn->find_prop(names().make("touchedActor")))
                std::memcpy(parms + p->offset, &actor, sizeof actor);
            if (Property* p = fn->find_prop(names().make("HitComponent")))
                std::memcpy(parms + p->offset, &component, sizeof component);
        }, [&](Function* fn, const uint8_t* parms) {
            if (fn->return_prop) collides = bool_get(fn->return_prop, parms + fn->return_prop->offset);
        });
        Object* blocker = collides ? actor : nullptr;
        w.event(controller, "setUnshrinkBlockActor", fill_first_object_parm, &blocker);
        return blocked || collides;
    };
    bool blocked = false;
    SweepHit hit;
    if (auto* collision = movement_collision(); collision &&
        collision->sweep_cylinder(candidate.location, candidate.location, radius, height, &hit))
        blocked = test_hit(hit.actor, hit.component);
    for (Object* other : w.actors()) {
        if (blocked) break;
        if (other == self || other == hit.actor || !w.is_live(other) || !w.get_bool(other, "bCollideActors")) continue;
        const ActorShape shape = actor_shape(w, other);
        if (shapes_overlap(candidate, shape)) blocked = test_hit(other, shape.component);
    }
    w.set_vec(self, "LastSafeVerifyUnShrinkPoint", blocked ? Vec3{} : candidate.location);
    if (r) put_bool(r, !blocked || w.get_byte(self, "Physics") == 15);
}

void n_IsDoingRangeBlendSpecialMove(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    const uint8_t move = W(vm, f).get_byte(self, "SpecialMove");
    if (r) put_bool(r, move >= 20 && move <= 28);
}

void n_IsDoingComboBlendSpecialMove(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    const uint8_t move = W(vm, f).get_byte(self, "SpecialMove");
    if (r) put_bool(r, move > 12 && move < 17);
}

void n_IsDoingSpecialMove(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const uint8_t move = vm.get_byte(f);
    vm.finish(f);
    World& w = W(vm, f);
    if (r) put_bool(r, w.get_byte(self, "SpecialMove") == move &&
                         !w.get_bool(self, "bEndingSpecialMove"));
}
#endif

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
// by path. Scaleform is not implemented, so the call is dropped.
void n_GFxActionScriptVoid(Vm& vm, Frame& f, Object*, uint8_t* r) {
    std::string path = vm.get_str(f);
    vm.finish(f);
    (void)r;
    log_once(vm, "GFxUI.GFxMovie.ActionScriptVoid",
             "Scaleform is not implemented; ActionScript calls are dropped");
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
// --- combat-path Engine natives (W1 closure batch) --------------------------
// Standard UE3 Engine natives on Alice's combat path. Each keeps the
// script-visible state the engine writes (properties, flags, return values
// computable without the missing system) and logs once, per native, what this
// runtime does not simulate (rigid-body physics, cloth, debug rendering,
// camera-anim playback, UI, AI hearing).

// AActor::AutonomousPhysics (SUB_82588C90): the rigid-body early-out, then the
// replicated-acceleration rounding (0.1f * int(10 * a)), then performPhysics.
// The host pawn tick (movement.cpp, World::tick) is what integrates the move
// here, so the native keeps the rounding only.
void n_AutonomousPhysics(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    float dt = vm.get_float(f);
    vm.finish(f);
    (void)r;
    (void)dt;
    World& w = W(vm, f);
    if (!self || !w.is_live(self)) return;
    if (w.get_byte(self, "Physics") == 10 && w.get_byte(self, "Role") == 3) return;  // PHYS_RigidBody, ROLE_Authority
    Vec3 acc = w.get_vec(self, "Acceleration");
    acc.x = 0.1f * float(int32_t(10.f * acc.x));
    acc.y = 0.1f * float(int32_t(10.f * acc.y));
    acc.z = 0.1f * float(int32_t(10.f * acc.z));
    w.set_vec(self, "Acceleration", acc);
    log_once(vm, "Engine.Actor.AutonomousPhysics",
             "performPhysics is not run from the native; the host pawn tick integrates the rounded "
             "Acceleration against the level collision");
}

// AActor::ComponentList (SUB_826A9138): a foreach over the actor's components
// of BaseClass. Like AllOwnedComponents, only the components instantiated from
// the level's Components array exist here.
void n_ComponentList(Vm& vm, Frame& f, Object* self, uint8_t*) {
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
    log_once(vm, "Engine.Actor.ComponentList",
             "only components instantiated from the actor's Components array are visited; subobject "
             "components do not exist");
}

// AActor::DrawDebugBox / DrawDebugCone / DrawDebugCylinder / DrawDebugLine: the
// debug draw natives submit geometry to the debug line batcher. Nothing renders
// here, so the geometry is dropped and nothing is drawn.
void n_DrawDebugBox(Vm& vm, Frame& f, Object*, uint8_t*) {
    Vec3 center{}, extent{};
    vm.get_struct(f, &center, sizeof center);
    vm.get_struct(f, &extent, sizeof extent);
    (void)vm.get_byte(f);
    (void)vm.get_byte(f);
    (void)vm.get_byte(f);
    (void)vm.get_bool(f);
    vm.finish(f);
    log_once(vm, "Engine.Actor.DrawDebugBox",
             "debug rendering draws nothing; the box is dropped");
}
void n_DrawDebugCone(Vm& vm, Frame& f, Object*, uint8_t*) {
    Vec3 origin{}, direction{};
    vm.get_struct(f, &origin, sizeof origin);
    vm.get_struct(f, &direction, sizeof direction);
    (void)vm.get_float(f);
    (void)vm.get_float(f);
    (void)vm.get_float(f);
    (void)vm.get_int(f);
    uint8_t color[4] = {0};
    vm.get_struct(f, color, sizeof color);
    (void)vm.get_bool(f);
    vm.finish(f);
    log_once(vm, "Engine.Actor.DrawDebugCone",
             "debug rendering draws nothing; the cone is dropped");
}
void n_DrawDebugCylinder(Vm& vm, Frame& f, Object*, uint8_t*) {
    Vec3 start{}, end{};
    vm.get_struct(f, &start, sizeof start);
    vm.get_struct(f, &end, sizeof end);
    (void)vm.get_float(f);
    (void)vm.get_int(f);
    (void)vm.get_byte(f);
    (void)vm.get_byte(f);
    (void)vm.get_byte(f);
    (void)vm.get_bool(f);
    vm.finish(f);
    log_once(vm, "Engine.Actor.DrawDebugCylinder",
             "debug rendering draws nothing; the cylinder is dropped");
}
void n_DrawDebugLine(Vm& vm, Frame& f, Object*, uint8_t*) {
    Vec3 start{}, end{};
    vm.get_struct(f, &start, sizeof start);
    vm.get_struct(f, &end, sizeof end);
    (void)vm.get_byte(f);
    (void)vm.get_byte(f);
    (void)vm.get_byte(f);
    (void)vm.get_bool(f);
    vm.finish(f);
    log_once(vm, "Engine.Actor.DrawDebugLine",
             "debug rendering draws nothing; the line is dropped");
}

// AActor::IsPlayerOwned (SUB_823D6CB0): GetTopOwner()->GetAController() and its
// IsPlayerOwner() (AController::IsPlayerOwner returns bIsPlayer). Fully
// computable here: the owner chain and controller class checks are script state.
void n_IsPlayerOwned(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    World& w = W(vm, f);
    Object* top = self;
    for (int guard = 0; top && guard < 64; ++guard) {
        Object* owner = obj_ref(w, top, "Owner");
        if (!owner) break;
        top = owner;
    }
    Object* controller = nullptr;
    if (top) {
        Class* ctrl = vm.linker().find_class("Engine.Controller");
        Class* pawn = vm.linker().find_class("Engine.Pawn");
        if (ctrl && top->is_a(ctrl))
            controller = top;
        else if (pawn && top->is_a(pawn))
            controller = obj_ref(w, top, "Controller");
    }
    bool owned = false;
    if (controller && controller->props) {
        if (Property* p = class_prop(controller, "bIsPlayer"))
            owned = p->pk == PropKind::Bool && bool_get(p, controller->props + p->offset);
    }
    if (r) put_bool(r, owned);
}

// AActor::SetNetUpdateTime (SUB_8258BFC0): NetUpdateTime = NewUpdateTime.
void n_SetNetUpdateTime(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    float t = vm.get_float(f);
    vm.finish(f);
    (void)r;
    World& w = W(vm, f);
    if (!self || !w.is_live(self)) return;
    w.set_float(self, "NetUpdateTime", t);
}

// Removes `item` from a struct array (the SkeletalMeshComponent Attachments
// list) by its Component field.
// Find an attachment by its Component reference. With a search queue, also
// collect nested skeletal meshes for the owner's attachment walk.
bool remove_skeletal_attachment(Object* mesh, Object* component, std::vector<Object*>* pending = nullptr) {
    Property* ap = class_prop(mesh, "Attachments");
    if (!ap || ap->pk != PropKind::Array || !mesh->props) return false;
    Property* inner = prop_inner(ap);
    if (!inner || inner->pk != PropKind::Struct || !inner->ref || inner->elem_size <= 0) return false;
    Property* cp = static_cast<Struct*>(inner->ref)->find_prop(names().make("Component"));
    if (!cp || (cp->pk != PropKind::Component && cp->pk != PropKind::Object)) return false;
    auto* arr = reinterpret_cast<ScriptArray*>(mesh->props + ap->offset);
    const int32_t size = inner->elem_size;
    for (int32_t i = 0; i < arr->num; ++i) {
        auto* slot = static_cast<uint8_t*>(arr->data) + size_t(i) * size;
        Object* child = nullptr;
        std::memcpy(&child, slot + cp->offset, sizeof child);
        if (child == component) {
            // The cooked Attachment struct contains only fixed-size fields.
            std::memmove(slot, slot + size, size_t(arr->num - i - 1) * size);
            array_resize(*arr, arr->num - 1, size);
            return true;
        }
        if (pending && child && class_prop(child, "Attachments")) pending->push_back(child);
    }
    return false;
}

Object* unlink_owner_skeletal_attachment(Object* owner, Object* component) {
    std::vector<Object*> pending;
    for (const char* field : {"AllComponents", "Components"}) {
        const ScriptArray* components = object_array(owner, field);
        if (!components) continue;
        for (int32_t i = 0; i < components->num; ++i) {
            Object* mesh = object_array_at(*components, i);
            if (class_prop(mesh, "Attachments")) pending.push_back(mesh);
        }
    }
    std::set<Object*> visited;
    for (size_t i = 0; i < pending.size(); ++i) {
        Object* mesh = pending[i];
        if (visited.insert(mesh).second && remove_skeletal_attachment(mesh, component, &pending))
            return mesh;
    }
    return nullptr;
}

// UE3 uses bAttached for scene attachment and verifies direct membership in
// Owner.Components before detaching from the actor. AMR's skeletal natives
// also have an attachment path that sets a parent pointer without bAttached.
bool detach_component(World& w, Object* self) {
    if (!self || !self->props) return false;
    Object* owner = obj_ref(w, self, "Owner");
    Object* mesh = obj_ref(w, self, "AttachedToSkelComponent");
    const bool attached = bool_on(self, "bAttached");
    if (!mesh && !attached) return false;
    const bool cross_actor = mesh && owner != obj_ref(w, mesh, "Owner");
    const bool direct = attached && !cross_actor &&
                        (!owner || array_remove(owner, "Components", self));
    if (mesh) {
        remove_skeletal_attachment(mesh, self);
#ifdef AMR_HOST_NAVIGATION
        // Also drops the host socket record that drives the attached transform.
        w.set_skeletal_attachment(self, nullptr);
#else
        Property* parent = class_prop(self, "AttachedToSkelComponent");
        Object* none = nullptr;
        std::memcpy(self->props + parent->offset, &none, sizeof none);
#endif
    } else if (!direct) {
        mesh = unlink_owner_skeletal_attachment(owner, self);
    }
    if (!direct && !mesh) return false;
    if (direct || (owner && owner == obj_ref(w, mesh, "Owner"))) {
        array_remove(owner, "AllComponents", self);
        w.set_object(self, "Owner", nullptr);
    }
    set_bool_on(self, "bAttached", false);
    return true;
}

void n_DetachFromAny(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    if (detach_component(W(vm, f), self))
        log_once(vm, "Engine.ActorComponent.DetachFromAny",
                 "attachment state is cleared; scene and physics notifications are omitted");
}

// UDecalComponent::ResetToDefaults: detach a live component and restore
// its script-visible component fields from the archetype.
void n_DecalResetToDefaults(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    if (!self || !self->cls || !self->props) return;
    for (const Object* owner = self; owner; owner = owner->outer) {
        if (owner->flags & (RF_ClassDefaultObject | RF_ArchetypeObject)) return;
    }

    set_bool_on(self, "bHasBeenAttached", false);
    detach_component(W(vm, f), self);
    auto* defaults = self->archetype ? self->archetype : self->cls->cdo;
    Class* component = vm.linker().find_class("Engine.ActorComponent");
    if (component && defaults && defaults->props) {
        constexpr uint64_t skip = CPF_Native | CPF_DuplicateTransient | CPF_Component;
        for (const Property* prop : self->cls->all_props) {
            if ((prop->prop_flags & skip) || !prop->outer || prop->outer->kind != ObjKind::Class ||
                !class_is_a(static_cast<const Class*>(prop->outer), component)) continue;
            const Property* source = defaults->cls ? defaults->cls->find_prop(prop->name) : nullptr;
            if (source == prop)
                prop_copy(prop, self->props + prop->offset, defaults->props + source->offset);
        }
    }
    log_once(vm, "Engine.DecalComponent.ResetToDefaults",
             "component state is restored from its archetype; the host has no projected decal resources");
}

// Stock cameras preallocate eight instances in PostBeginPlay. Cameras that
// skip that script path grow their pool on demand up to the same limit.
constexpr int32_t kMaxActiveCameraAnims = 8;

void finish_camera_anim(World& w, Object* inst) {
    set_bool_on(inst, "bFinished", true);
    for (const char* field : {"MoveTrack", "MoveInst", "SourceAnimNode"})
        w.set_object(inst, field, nullptr);
}

void release_camera_anim(Object* camera, Object* inst) {
    if (array_remove(camera, "ActiveAnims", inst))
        array_add(camera, "FreeAnims", inst);
}

void recycle_finished_camera_anims(World& w, Object* camera, float dt) {
    ScriptArray* active = object_array(camera, "ActiveAnims");
    if (!active) return;
    for (int32_t i = active->num; i-- > 0;) {
        Object* inst = object_array_at(*active, i);
        if (!inst) {
            object_array_remove_at(*active, i);
            continue;
        }
        if (dt > 0.f && !bool_on(inst, "bFinished")) {
            Object* anim = w.get_object(inst, "CamAnim");
            const float length = w.get_float(anim, "AnimLength");
            const float rate = float_on(inst, "PlayRate", 1.f);
            float time = float_on(inst, "CurTime", 0.f) + dt * rate;
            const bool loop = bool_on(inst, "bLooping");
            if (loop && length > 0.f && time > length) time -= length;
            set_float_on(inst, "CurTime", time);
            const float blend_out = float_on(inst, "BlendOutTime", 0.f);
            if (bool_on(inst, "bBlendingOut")) {
                const float elapsed = float_on(inst, "CurBlendOutTime", 0.f) + dt;
                set_float_on(inst, "CurBlendOutTime", std::min(elapsed, blend_out));
                if (elapsed >= blend_out) finish_camera_anim(w, inst);
            }
            if (!anim || (!loop && time > length)) finish_camera_anim(w, inst);
            const float remaining = float_on(inst, "RemainingTime", 0.f);
            if (remaining > 0.f && !bool_on(inst, "bFinished")) {
                set_float_on(inst, "RemainingTime", remaining - dt);
                if (remaining <= dt) {
                    if (blend_out <= 0.f) finish_camera_anim(w, inst);
                    else {
                        set_bool_on(inst, "bBlendingOut", true);
                        set_float_on(inst, "CurBlendOutTime", 0.f);
                    }
                }
            }
        }
        if (bool_on(inst, "bFinished")) {
            finish_camera_anim(w, inst);
            release_camera_anim(camera, inst);
        }
    }
}

Object* find_active_anim_inst(World& w, Object* camera, Object* anim) {
    const ScriptArray* active = object_array(camera, "ActiveAnims");
    if (!active || !anim) return nullptr;
    for (int32_t i = 0; i < active->num; ++i) {
        Object* inst = object_array_at(*active, i);
        if (w.get_object(inst, "CamAnim") == anim) return inst;
    }
    return nullptr;
}

Object* take_camera_anim(Vm& vm, Object* camera) {
    ScriptArray* active = object_array(camera, "ActiveAnims");
    ScriptArray* free = object_array(camera, "FreeAnims");
    if (!active || !free || active->num >= kMaxActiveCameraAnims) return nullptr;
    Object* inst = nullptr;
    while (free->num > 0 && !inst) {
        inst = object_array_at(*free, free->num - 1);
        object_array_remove_at(*free, free->num - 1);
    }
    if (!inst) {
        Class* cls = vm.linker().find_class("Engine.CameraAnimInst");
        if (!cls || cls->intrinsic) return nullptr;
        inst = vm.new_object(cls, camera, names().make("CameraAnimInst"));
    }
    if (Object* defaults = inst->cls->cdo) {
        for (const char* field : {"TransientScaleModifier", "PlaySpace"}) {
            Property* prop = class_prop(inst, field);
            if (prop && defaults->props)
                prop_copy(prop, inst->props + prop->offset, defaults->props + prop->offset);
        }
    }
    finish_camera_anim(*vm.world, inst);
    array_add(camera, "ActiveAnims", inst);
    return inst;
}

// UCameraAnimInst::Play: fills the instance's play state. The random start
// offset is drawn only when bRandomStartTime is set (appFrand is evaluated in
// that branch alone), so ordinary plays leave the global RNG untouched.
void camera_anim_inst_play(Vm& vm, Object* inst, Object* anim, bool gameplay_cam, float rate,
                           float scale, float blend_in, float blend_out, bool loop,
                           bool random_start, float duration) {
    World& w = *vm.world;
    set_bool_on(inst, "bGamePlayCamera", gameplay_cam);
    // UCameraAnimInst::Play only fills the instance when the anim has a group.
    if (!anim || !w.get_object(anim, "CameraInterpGroup")) return;
    set_bool_on(inst, "bFinished", false);
    set_bool_on(inst, "bBlendingIn", true);
    set_bool_on(inst, "bBlendingOut", false);
    set_float_on(inst, "CurBlendInTime", 0.f);
    set_float_on(inst, "CurBlendOutTime", 0.f);
    const float anim_length = w.get_float(anim, "AnimLength");
    float cur_time = 0.f;
    if (random_start) {
        // The same deterministic draw FRand uses (the original uses the CRT rand).
        const float draw = float(core_natives_random_draw() >> 8) / 16777216.f;
        cur_time = draw * anim_length;
    }
    set_float_on(inst, "CurTime", cur_time);
    w.set_object(inst, "CamAnim", anim);
    set_float_on(inst, "PlayRate", rate);
    set_float_on(inst, "BasePlayScale", scale);
    set_float_on(inst, "BlendInTime", blend_in);
    set_float_on(inst, "BlendOutTime", blend_out);
    set_bool_on(inst, "bLooping", loop);
    set_float_on(inst, "RemainingTime", duration > 0.f ? duration - blend_out : 0.f);
}

// UCameraAnimInst::Update: re-parameterizes a live instance (bSingleInstance),
// preserving CurTime/bLooping/CamAnim and reversing an active blend-out.
void camera_anim_inst_update(Object* inst, float rate, float scale, float blend_in,
                             float blend_out, float duration) {
    if (bool_on(inst, "bBlendingOut")) {
        set_bool_on(inst, "bBlendingOut", false);
        set_float_on(inst, "CurBlendOutTime", 0.f);
        set_bool_on(inst, "bBlendingIn", true);
        set_float_on(inst, "CurBlendInTime", blend_in);
    }
    set_float_on(inst, "PlayRate", rate);
    set_float_on(inst, "BasePlayScale", scale);
    set_float_on(inst, "BlendInTime", blend_in);
    set_float_on(inst, "BlendOutTime", blend_out);
    set_float_on(inst, "RemainingTime", duration > 0.f ? duration - blend_out : 0.f);
    set_bool_on(inst, "bFinished", false);
}

void n_PlayCameraAnim(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* anim = vm.get_object(f);
    bool gameplay_cam = vm.get_bool(f);
    if (!vm.last_parm_given()) gameplay_cam = false;
    float rate = vm.get_float(f);
    if (!vm.last_parm_given()) rate = 1.f;
    float scale = vm.get_float(f);
    if (!vm.last_parm_given()) scale = 1.f;
    float blend_in = vm.get_float(f);
    if (!vm.last_parm_given()) blend_in = 0.f;
    float blend_out = vm.get_float(f);
    if (!vm.last_parm_given()) blend_out = 0.f;
    bool loop = vm.get_bool(f);
    if (!vm.last_parm_given()) loop = false;
    bool random_start = vm.get_bool(f);
    if (!vm.last_parm_given()) random_start = false;
    float duration = vm.get_float(f);
    if (!vm.last_parm_given()) duration = 0.f;
    bool single = vm.get_bool(f);
    if (!vm.last_parm_given()) single = false;
    vm.finish(f);
    World& w = W(vm, f);
    recycle_finished_camera_anims(w, self, 0.f);
    Object* inst = nullptr;
    if (single) inst = find_active_anim_inst(w, self, anim);
    if (inst) {
        // bSingleInstance with a live instance: Update, not Play.
        camera_anim_inst_update(inst, rate, scale, blend_in, blend_out, duration);
    } else {
        inst = take_camera_anim(vm, self);
        if (inst) {
            camera_anim_inst_play(vm, inst, anim, gameplay_cam, rate, scale, blend_in, blend_out,
                                  loop, random_start, duration);
            if (bool_on(inst, "bFinished")) release_camera_anim(self, inst);
        }
    }
    log_once(vm, "Engine.Camera.PlayCameraAnim",
             "camera-anim playback is not simulated (no interp track drives the camera); the "
             "CameraAnimInst is kept in the camera's ActiveAnims and its parameters and flags "
             "are written");
    if (r) put_object(r, inst);
}

void n_StopCameraAnim(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* inst = vm.get_object(f);
    bool immediate = vm.get_bool(f);
    if (!vm.last_parm_given()) immediate = false;
    vm.finish(f);
    const ScriptArray* active = object_array(self, "ActiveAnims");
    if (!inst || !active) return;
    for (int32_t i = 0; i < active->num; ++i) {
        if (object_array_at(*active, i) != inst) continue;
        if (immediate || bool_on(inst, "bFinished") || float_on(inst, "BlendOutTime", 0.f) <= 0.f) {
            finish_camera_anim(W(vm, f), inst);
            release_camera_anim(self, inst);
        } else {
            set_bool_on(inst, "bBlendingOut", true);
            set_float_on(inst, "CurBlendOutTime", 0.f);
        }
        break;
    }
}

// UClothComponent::DeleteSimulator (SUB_82537518): tears down the cloth
// simulation. There is no cloth simulator; nothing script-visible changes.
void n_ClothDeleteSimulator(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    (void)r;
    log_once(vm, "Engine.ClothComponent.DeleteSimulator",
             "there is no cloth simulator; the previous cloth simulation is not torn down because "
             "none exists");
}

// AEmitterCameraLensEffectBase::UpdateLocation (SUB_824FF038): flips the camera
// rotation's X/Y axes, scales the distance for the FOV, and moves the lens
// effect to CamLoc + X * DistAdjustedForFOV with the flipped rotation.
void n_LensUpdateLocation(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    uint8_t loc_tmp[16] = {0};
    Property* loc_prop = nullptr;
    uint8_t* cam_loc_ref = vm.get_ref(f, loc_tmp, &loc_prop);
    uint8_t rot_tmp[16] = {0};
    Property* rot_prop = nullptr;
    uint8_t* cam_rot_ref = vm.get_ref(f, rot_tmp, &rot_prop);
    float fov = vm.get_float(f);
    Vec3 cam_loc{};
    Rot3 cam_rot{};
    if (cam_loc_ref) std::memcpy(&cam_loc, cam_loc_ref, sizeof cam_loc);
    if (cam_rot_ref) std::memcpy(&cam_rot, cam_rot_ref, sizeof cam_rot);
    vm.finish(f);
    (void)r;
    (void)loc_prop;
    (void)rot_prop;
    World& w = W(vm, f);
    if (!self || !w.is_live(self)) return;
    float ax[3], ay[3], az[3];
    rot_axes(cam_rot.pitch, cam_rot.yaw, cam_rot.roll, ax, ay, az);
    // FRotationMatrix M(CamRot); the particle faces +X, so flip X and Y.
    const float fx[3] = {-ax[0], -ax[1], -ax[2]};
    const float fy[3] = {-ay[0], -ay[1], -ay[2]};
    const float fz[3] = {az[0], az[1], az[2]};
    // FMatrix::Rotator() of the flipped matrix.
    const float k = 32768.f / 3.14159265358979323846f;
    const float fxz = detmath::sqrt(fx[0] * fx[0] + fx[1] * fx[1]);
    const int32_t pitch = ue_round(detmath::atan2(fx[2], fxz) * k);
    const int32_t yaw = ue_round(detmath::atan2(fx[1], fx[0]) * k);
    float sx[3], sy[3], sz[3];
    rot_axes(pitch, yaw, 0, sx, sy, sz);
    const float dot_z = fz[0] * sy[0] + fz[1] * sy[1] + fz[2] * sy[2];
    const float dot_y = fy[0] * sy[0] + fy[1] * sy[1] + fy[2] * sy[2];
    const int32_t roll = ue_round(detmath::atan2(dot_z, dot_y) * k);
    const float dist = w.get_float(self, "DistFromCamera") *
                       (detmath::tan(float(w.get_float(self, "BaseFOV") * 0.5f * kPiOver180)) /
                        detmath::tan(float(fov * 0.5f * kPiOver180)));
    Vec3 loc{cam_loc.x + ax[0] * dist, cam_loc.y + ax[1] * dist, cam_loc.z + ax[2] * dist};
    w.set_vec(self, "Location", loc);
    w.set_rot(self, "Rotation", Rot3{pitch, yaw, roll});
    log_once(vm, "Engine.EmitterCameraLensEffectBase.UpdateLocation",
             "the lens effect is moved and rotated from the camera POV; its particle system and "
             "component update are not simulated");
}

// UEngine::IsEditor (SUB_825853E0): GIsEditor. This is the game, so false.
void n_IsEditor(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    if (r) put_bool(r, false);
}

// The stock world caches the first gravity lookup. A GravityVolume
// overrides the value, including zero, before rigid-body scaling.
void n_GetGravityZ(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    vm.finish(f);
    World& world = W(vm, f);
    Object* info = world.world_info();
    Object* volume = world.get_object(self, "PhysicsVolume");
    float gravity = 0.f;
    if (volume && volume->is_a(world.linker().find_class("Engine.GravityVolume"))) {
        gravity = world.get_float(volume, "GravityZ");
    } else {
        gravity = world.get_float(info, "WorldGravityZ");
        if (gravity == 0.f) {
            gravity = world.get_float(info, "GlobalGravityZ");
            if (gravity == 0.f)
                gravity = world.get_float(info, "DefaultGravityZ");
            world.set_float(info, "WorldGravityZ", gravity);
        }
    }
    constexpr uint8_t rigid_body = 10;
    if (world.get_byte(self, "Physics") == rigid_body)
        gravity *= world.get_float(info, "RBPhysicsGravityScaling");
    if (result) put_float(result, gravity);
}

void n_GetActorTargetLocation(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    vm.get_object(f);
    vm.get_bool(f);
    vm.finish(f);
    if (result) put_vec(result, W(vm, f).get_vec(self, "Location"));
}

void reset_projectile_knockback(World& world, Object* weapon, Object* projectile) {
    auto* config = world.get_object(weapon, "DefaultCombatGlobalConfig");
    auto* rows = world.prop_of(config, "KnockBackParas");
    auto* selected = world.prop_of(projectile, "KnockBackParameter");
    auto* layout = prop_struct_type(selected);
    auto* id = world.prop_of(projectile, "KnockBackID");
    if (!layout || !id) return;
    int32_t index = -1;
    std::memcpy(&index, projectile->props + id->offset, sizeof index);
    float scale = 0.f;
    float duration = -1.f;
    const auto* scale_prop = layout->find_prop(names().make("KnockBackScale"));
    const auto* time_prop = layout->find_prop(names().make("KnockBackTotalTime"));
    if (!scale_prop || !time_prop) return;
    auto* inner = prop_inner(rows);
    if (rows && prop_struct_type(inner) == layout) {
        const auto& array = *reinterpret_cast<const ScriptArray*>(config->props + rows->offset);
        if (array.data && index >= 0 && index < array.num) {
            const auto* row = static_cast<const uint8_t*>(array.data) + size_t(index) * inner->elem_size;
            std::memcpy(&scale, row + scale_prop->offset, sizeof scale);
            std::memcpy(&duration, row + time_prop->offset, sizeof duration);
        }
    }
    auto* dest = projectile->props + selected->offset;
    put_float(dest + scale_prop->offset, scale);
    put_float(dest + time_prop->offset, duration);
}

void reset_projectile(Vm& vm, Frame& f, Object* weapon, Object* projectile) {
    if (!projectile) return;
    World& world = W(vm, f);
    reset_attack_actor_info(world.get_object(projectile, "RangeAttackActorList"));
    const auto check_radius = world.get_float(projectile, "CheckRadius");
    if (check_radius > world.get_float(projectile, "DamageRadius"))
        world.set_float(projectile, "DamageRadius", check_radius + 20.f);
    world.set_bool(projectile, "bInExplodeDamage", false);
    world.set_float(projectile, "RadiusDamageLeftTime", world.get_float(projectile, "RadiusDamageTime"));
    reset_projectile_knockback(world, weapon, projectile);
    world.set_float(projectile, "ProjectFileAngleCurveStartValue",
                    world.get_float(weapon, "ProjectFileAngleCurveStartValue"));
    world.set_byte(projectile, "ManuallyCurveType", world.get_byte(weapon, "ManuallyCurveType"));
    world.set_float(projectile, "CustomGravityScaling", 0.f);

    Object* trace = world.get_object(projectile, "ProjTrace");
    if (!trace) return;
    world.set_float(trace, "RefSpeed", world.get_float(projectile, "Speed"));
    for (const char* tolerance : {"AngleToleranceXY", "AngleToleranceZ"})
        world.set_float(trace, tolerance, world.get_float(projectile, tolerance));

    auto* instigator = world.get_object(weapon, "Instigator");
    auto* controller = world.get_object(instigator, "Controller");
    if (controller && controller->is_a(vm.linker().find_class("AliceGame.AlicePlayerController")))
        if (auto* state = vm.state_of(controller).state; state && state->name == names().make("FirstPersonView"))
            vm.fail(&f, "projectile first-person aim query (+0x45C) has no host binding");

    Object* target = nullptr;
    if (instigator && instigator->is_a(vm.linker().find_class("AliceGame.AlicePawn"))) {
        target = current_attack_target_actor(world, instigator);
    } else if (instigator && vm.find_function(instigator, names().make("GetCurrentAttackTargetActor"))) {
        if (!world.event_parms(instigator, "GetCurrentAttackTargetActor", {},
            [&](Function* fn, const uint8_t* parms) {
                if (fn->return_prop)
                    std::memcpy(&target, parms + fn->return_prop->offset, sizeof target);
            })) vm.fail(&f, "projectile target query failed");
    }
    const float max_distance = world.get_float(projectile, "MaxShotDist");
    Vec3 destination = world.get_vec(projectile, "Location");
    if (target) {
        if (!world.event_parms(target, "GetTargetLocation",
            [&](Function* fn, uint8_t* parms) { fill_first_object_parm(fn, parms, &weapon); },
            [&](Function* fn, const uint8_t* parms) {
                std::memcpy(&destination, parms + fn->return_prop->offset, sizeof destination);
            })) vm.fail(&f, "projectile target aiming point query failed");
    } else {
        const auto velocity = world.get_vec(projectile, "Velocity");
        const float squared = velocity.x * velocity.x + velocity.y * velocity.y + velocity.z * velocity.z;
        if (squared >= 1e-8f) {
            const float distance = squared == 1.f ? max_distance : max_distance / detmath::sqrt(squared);
            destination = {destination.x + velocity.x * distance, destination.y + velocity.y * distance,
                           destination.z + velocity.z * distance};
        }
    }
    world.set_object(trace, "TargetEnemyActor", target);
    world.set_vec(trace, "DestLocation", destination);

    // Every concrete initializer runs its base body first. REQ-0031 establishes
    // the arguments and relocation order, but doesn't identify the base writes.
    vm.fail(&f, "native not implemented: AliceGame.AliceGameProjectileTrace.InitProjectileParameter");
}

void n_ResetProjectileInitPara(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* projectile = vm.get_object(f);
    vm.finish(f);
    reset_projectile(vm, f, self, projectile);
}

void n_EyeStaffResetProjectileInitPara(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* projectile = vm.get_object(f);
    vm.finish(f);
    World& world = W(vm, f);
    if (Object* trace = world.get_object(projectile, "ProjTrace")) {
        if (trace->is_a(vm.linker().find_class("AliceGame.AliceGameProjectileTrace_MagicRandomCurve")))
            set_int_on(trace, "TraceIndex", int32_t(core_natives_crt_random_draw() % 3));
        if (trace->is_a(vm.linker().find_class("AliceGame.PepperGrinderPrimaryProjectileTrace"))) {
            const auto* property = world.prop_of(self, "FireSocketArray");
            if (const auto* inner = prop_inner(property); inner && inner->pk == PropKind::Name) {
                const auto& sockets = *reinterpret_cast<const ScriptArray*>(self->props + property->offset);
                if (sockets.data && sockets.num > 0) {
                    const auto index = core_natives_crt_random_draw() % uint32_t(sockets.num);
                    world.set_name(trace, "ReplacedFireSocket", static_cast<const Name*>(sockets.data)[index]);
                }
            }
        }
    }
    reset_projectile(vm, f, self, projectile);
}

// UE3 Weapon.ProjectileFire uses the physical start, then re-aims from it
// if it differs from the view ray. Preserve the virtual GetMuzzleLoc.
void n_GetPhysicalFireStartLoc(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    Vec3 aim{};
    vm.get_struct(f, &aim, sizeof aim);
    vm.finish(f);
    World& world = W(vm, f);
    Vec3 muzzle{};
    if (!world.event_parms(self, "GetMuzzleLoc", {}, [&](Function* fn, const uint8_t* parms) {
            if (fn->return_prop) std::memcpy(&muzzle, parms + fn->return_prop->offset, sizeof muzzle);
        })) vm.fail(&f, "Weapon.GetMuzzleLoc failed");

    Object* instigator = world.get_object(self, "Instigator");
    Object* cylinder = obj_ref(world, instigator, "CylinderComponent");
    constexpr float kNearlyZero = 0.0001f;
    if (cylinder && (std::fabs(aim.x) >= kNearlyZero || std::fabs(aim.y) >= kNearlyZero ||
                     std::fabs(aim.z) >= kNearlyZero)) {
        const Vec3 loc = world.get_vec(instigator, "Location");
        const Vec3 offset = world.get_vec(cylinder, "Translation");
        const float center_x = loc.x - offset.x;
        const float center_y = loc.y - offset.y;
        const float radius = world.get_float(cylinder, "CollisionRadius");
        const auto distance = [&](Vec3 point) {
            float x = point.x - center_x;
            float y = point.y - center_y;
            return detmath::sqrt(x * x + y * y);
        };
        const float outward = distance(muzzle);
        if (outward > radius) {
            muzzle = {muzzle.x - aim.x * outward, muzzle.y - aim.y * outward,
                      muzzle.z - aim.z * outward};
            const float pulled = distance(muzzle);
            if (pulled >= radius && pulled > kNearlyZero) {
                const float correction = (pulled - radius + 2.0f) / pulled;
                muzzle.x += (center_x - muzzle.x) * correction;
                muzzle.y += (center_y - muzzle.y) * correction;
            }
        }
    }
    if (result) std::memcpy(result, &muzzle, sizeof muzzle);
}

// APawn::GetPawnViewLocation (retail 0x82575308, a native event): Location
// raised by BaseEyeHeight along world Z. The cooked AliceGame script declares
// no override, so AlicePawn and the grunts use this body.
void n_GetPawnViewLocation(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    World& w = W(vm, f);
    Vec3 view = w.get_vec(self, "Location");
    view.z += w.get_float(self, "BaseEyeHeight");
    if (r) std::memcpy(r, &view, sizeof view);
}

// APawn::GetViewRotation (retail 0x825752A0, a native event): the
// controller's Rotation; without a controller, a non-authority pawn that a
// local PlayerController views uses its BlendedTargetViewRotation; otherwise
// the pawn's own Rotation. The cooked AliceGame script declares no override.
void n_GetViewRotation(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    World& w = W(vm, f);
    constexpr uint8_t kRoleAuthority = 3;
    Rot3 view = w.get_rot(self, "Rotation");
    if (Object* controller = w.get_object(self, "Controller")) {
        view = w.get_rot(controller, "Rotation");
    } else if (w.get_byte(self, "Role") < kRoleAuthority) {
        LocalPlayer* player = w.local_player();
        Object* pc = player ? player->controller() : nullptr;
        if (pc && w.get_object(pc, "ViewTarget") == self)
            view = w.get_rot(pc, "BlendedTargetViewRotation");
    }
    if (r) std::memcpy(r, &view, sizeof view);
}

// APawn::IsPlayerPawn (SUB_82575258): Controller && Controller->bIsPlayer.
void n_IsPlayerPawn(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    World& w = W(vm, f);
    Object* controller = self ? w.get_object(self, "Controller") : nullptr;
    bool is_player = false;
    if (controller && controller->props) {
        if (Property* p = class_prop(controller, "bIsPlayer"))
            is_player = p->pk == PropKind::Bool && bool_get(p, controller->props + p->offset);
    }
    if (r) put_bool(r, is_player);
}

// APawn::SetRootMotionInterpCurrentTime (SUB_82575708): stores the interpolation
// sample time; the optional skel-pose root-motion extraction is not simulated.
void n_SetRootMotionInterpCurrentTime(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    float in_time = vm.get_float(f);
    (void)vm.get_float(f);  // DeltaTime
    bool update_pose = vm.get_bool(f);
    if (!vm.last_parm_given()) update_pose = false;
    vm.finish(f);
    (void)r;
    World& w = W(vm, f);
    if (!self || !w.is_live(self)) return;
    w.set_float(self, "RootMotionInterpCurrentTime", in_time);
    if (update_pose)
        log_once(vm, "Engine.Pawn.SetRootMotionInterpCurrentTime",
                 "the skel-pose root-motion extraction is not simulated; RootMotionInterpCurrentTime "
                 "is written");
}

// UPhysicsAssetInstance natives (SUB_824F2EE0 family): they all walk the
// instance's Bodies and set per-body PhysX state. This runtime has no
// articulated bodies, so there is nothing to write; GetTotalMassBelowBone sums
// zero body masses and returns 0, exactly what the engine returns when the
// asset/mesh is absent or no body participates.
void consume_bone_names(Vm& vm, Frame& f) {
    ScriptArray tmp{};
    (void)vm.get_ref(f, reinterpret_cast<uint8_t*>(&tmp));
    // get_ref deep-copies a non-empty array into tmp; free that copy.
    array_free(tmp);
}

void n_GetTotalMassBelowBone(Vm& vm, Frame& f, Object*, uint8_t* r) {
    (void)vm.get_name(f);
    (void)vm.get_object(f);
    (void)vm.get_object(f);
    vm.finish(f);
    log_once(vm, "Engine.PhysicsAssetInstance.GetTotalMassBelowBone",
             "there are no articulated bodies, so the mass below the bone sums to 0");
    if (r) put_float(r, 0.f);
}

void n_SetAllMotorsAngularDriveParams(Vm& vm, Frame& f, Object*, uint8_t* r) {
    (void)vm.get_float(f);
    (void)vm.get_float(f);
    (void)vm.get_float(f);
    (void)vm.get_object(f);
    (void)vm.get_bool(f);
    vm.finish(f);
    (void)r;
    log_once(vm, "Engine.PhysicsAssetInstance.SetAllMotorsAngularDriveParams",
             "there are no motors on any body; the drive parameters are dropped");
}

void n_SetAllMotorsAngularPositionDrive(Vm& vm, Frame& f, Object*, uint8_t* r) {
    (void)vm.get_bool(f);
    (void)vm.get_bool(f);
    (void)vm.get_object(f);
    (void)vm.get_bool(f);
    vm.finish(f);
    (void)r;
    log_once(vm, "Engine.PhysicsAssetInstance.SetAllMotorsAngularPositionDrive",
             "there are no motors on any body; the swing/twist drive flags are dropped");
}

void n_SetNamedBodiesFixed(Vm& vm, Frame& f, Object*, uint8_t* r) {
    (void)vm.get_bool(f);
    consume_bone_names(vm, f);
    (void)vm.get_object(f);
    (void)vm.get_bool(f);
    (void)vm.get_bool(f);
    vm.finish(f);
    (void)r;
    log_once(vm, "Engine.PhysicsAssetInstance.SetNamedBodiesFixed",
             "there are no bodies to fix or unfix; the bone list is consumed and dropped");
}

void n_SetNamedRBBoneSprings(Vm& vm, Frame& f, Object*, uint8_t* r) {
    (void)vm.get_bool(f);
    consume_bone_names(vm, f);
    (void)vm.get_float(f);
    (void)vm.get_float(f);
    (void)vm.get_object(f);
    vm.finish(f);
    (void)r;
    log_once(vm, "Engine.PhysicsAssetInstance.SetNamedRBBoneSprings",
             "there are no bodies to spring; the bone list and spring strengths are dropped");
}

// APlayerController::GetViewTarget (SUB_825770F0): the PlayerCamera branch
// returns the camera's view target with its validity rules; otherwise the
// controller's ViewTarget, falling back to the pawn (then the controller).
Object* struct_target_field(World& w, Object* o, const char* prop_name) {
    if (!o || !o->cls || !o->props) return nullptr;
    Property* p = o->cls->find_prop(names().make(prop_name));
    if (!p || p->pk != PropKind::Struct || !p->ref) return nullptr;
    Property* t = static_cast<Struct*>(p->ref)->find_prop(names().make("Target"));
    if (!t || (t->pk != PropKind::Object && t->pk != PropKind::Component)) return nullptr;
    Object* v = nullptr;
    std::memcpy(&v, o->props + p->offset + t->offset, sizeof v);
    return v;
}

void set_struct_target_field(Object* o, const char* prop_name, Object* value) {
    if (!o || !o->cls || !o->props) return;
    Property* p = o->cls->find_prop(names().make(prop_name));
    if (!p || p->pk != PropKind::Struct || !p->ref) return;
    Property* t = static_cast<Struct*>(p->ref)->find_prop(names().make("Target"));
    if (!t || (t->pk != PropKind::Object && t->pk != PropKind::Component)) return;
    std::memcpy(o->props + p->offset + t->offset, &value, sizeof value);
}

void n_GetViewTarget(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    World& w = W(vm, f);
    Object* result = nullptr;
    Object* cam = self ? obj_ref(w, self, "PlayerCamera") : nullptr;
    if (cam) {
        // ACamera::GetViewTarget: the pending target first, then ViewTarget,
        // both validity-checked; the camera's owner pawn is the fallback.
        Object* pending = struct_target_field(w, cam, "PendingViewTarget");
        if (pending && w.is_live(pending)) result = pending;
        if (!result) {
            Object* vt = struct_target_field(w, cam, "ViewTarget");
            if (vt && w.is_live(vt)) result = vt;
        }
        if (!result) {
            Object* pawn = self ? obj_ref(w, self, "Pawn") : nullptr;
            result = pawn && w.is_live(pawn) ? pawn : self;
            set_struct_target_field(cam, "ViewTarget", result);
        }
        // CheckViewTarget keeps the controller's ViewTarget in sync.
        if (self && self->props) {
            if (Property* p = class_prop(self, "ViewTarget"))
                if (p->pk == PropKind::Object)
                    std::memcpy(self->props + p->offset, &result, sizeof result);
        }
        log_once(vm, "Engine.PlayerController.GetViewTarget",
                 "the camera branch returns the camera's view target; PRI/RealViewTarget follow and "
                 "view-target blend events are not simulated");
    } else {
        Object* vt = self ? obj_ref(w, self, "ViewTarget") : nullptr;
        if (vt && w.is_live(vt)) {
            result = vt;
        } else {
            Object* pawn = self ? obj_ref(w, self, "Pawn") : nullptr;
            result = pawn && w.is_live(pawn) ? pawn : self;
            if (self && self->props) {
                if (Property* p = class_prop(self, "ViewTarget"))
                    if (p->pk == PropKind::Object)
                        std::memcpy(self->props + p->offset, &result, sizeof result);
            }
        }
    }
    if (r) put_object(r, result);
}

// UPrimitiveComponent::AddImpulse (SUB_827AB8B8): applies the impulse to the
// named body's PhysX actor. No rigid bodies exist here.
void n_PrimitiveAddImpulse(Vm& vm, Frame& f, Object*, uint8_t* r) {
    Vec3 impulse{};
    vm.get_struct(f, &impulse, sizeof impulse);
    Vec3 position{};
    vm.get_struct(f, &position, sizeof position);
    (void)vm.get_name(f);
    (void)vm.get_bool(f);
    vm.finish(f);
    (void)r;
    log_once(vm, "Engine.PrimitiveComponent.AddImpulse",
             "there is no rigid body; the impulse, position, bone and velocity-change flag are "
             "dropped");
}

// UPrimitiveComponent::SetCullDistance (SUB_823FBDC8): writes
// CachedMaxDrawDistance when it changes; the deferred reattach is render-only.
void n_SetCullDistance(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    float d = vm.get_float(f);
    vm.finish(f);
    (void)r;
    if (!self || !self->props) return;
    if (Property* p = class_prop(self, "CachedMaxDrawDistance")) {
        if (p->pk == PropKind::Float) {
            float cur = 0.f;
            std::memcpy(&cur, self->props + p->offset, 4);
            if (cur != d) std::memcpy(self->props + p->offset, &d, 4);
        }
    }
    log_once(vm, "Engine.PrimitiveComponent.SetCullDistance",
             "CachedMaxDrawDistance is written; the deferred reattach and bounds update are not "
             "simulated");
}

// UPrimitiveComponent::SetRBChannel (SUB_827AD1E0): RBChannel = Channel.
void n_SetRBChannel(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    uint8_t channel = vm.get_byte(f);
    vm.finish(f);
    (void)r;
    if (!self || !self->props) return;
    if (Property* p = class_prop(self, "RBChannel"))
        if (p->pk == PropKind::Byte) self->props[p->offset] = channel;
    log_once(vm, "Engine.PrimitiveComponent.SetRBChannel",
             "RBChannel is written; UpdatePhysicsToRBChannels has no physics bodies to update");
}

// UPrimitiveComponent::SetRBCollidesWithChannel (SUB_827AD078): sets one bit of
// the RBCollideWithChannels container. The container is a bitfield struct whose
// fields follow ERBCollisionChannel order, so the channel byte indexes them.
void n_SetRBCollidesWithChannel(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    uint8_t channel = vm.get_byte(f);
    bool collides = vm.get_bool(f);
    vm.finish(f);
    (void)r;
    if (!self || !self->props) return;
    Property* p = class_prop(self, "RBCollideWithChannels");
    if (!p || p->pk != PropKind::Struct || !p->ref) return;
    Struct* s = static_cast<Struct*>(p->ref);
    if (channel >= s->all_props.size()) return;
    Property* field = s->all_props[channel];
    if (field->pk != PropKind::Bool) return;
    bool_set(field, self->props + p->offset + field->offset, collides);
    log_once(vm, "Engine.PrimitiveComponent.SetRBCollidesWithChannel",
             "the channel bit is written; UpdatePhysicsToRBChannels has no physics bodies to update");
}

// UPrimitiveComponent::WakeRigidBody (SUB_827AA688): wakes the named body.
void n_WakeRigidBody(Vm& vm, Frame& f, Object*, uint8_t* r) {
    (void)vm.get_name(f);
    vm.finish(f);
    (void)r;
    log_once(vm, "Engine.PrimitiveComponent.WakeRigidBody",
             "there is no rigid body; the wake (and the named bone) is dropped");
}

// URB_BodyInstance::EnableBoneSpring (SUB_824F4B18): stores the linear/angular
// spring flags; the PhysX spring joint to the supplied target is not created.
void n_EnableBoneSpring(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    bool linear = vm.get_bool(f);
    bool angular = vm.get_bool(f);
    uint8_t target[64] = {0};
    Property* target_prop = nullptr;
    (void)vm.get_ref(f, target, &target_prop);
    vm.finish(f);
    (void)r;
    if (!self || !self->props) return;
    set_bool_on(self, "bEnableBoneSpringLinear", linear);
    set_bool_on(self, "bEnableBoneSpringAngular", angular);
    log_once(vm, "Engine.RB_BodyInstance.EnableBoneSpring",
             "the spring flags are written; the PhysX bone-spring joint to the target matrix is not "
             "created");
}

// USkeletalMeshComponent::FindBodyInstanceNamed (SUB_82717158): resolves the
// live body instance by bone name. This runtime has no body instances, so it
// returns None — the same result the engine gives when no body exists.
void n_FindBodyInstanceNamed(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    (void)vm.get_name(f);
    vm.finish(f);
    (void)self;
    log_once(vm, "Engine.SkeletalMeshComponent.FindBodyInstanceNamed",
             "there are no body instances; None is returned as when no body exists for the bone");
    if (r) put_object(r, nullptr);
}

// UUILabel::SetValue (SUB_8252C4E0): applies the text to the label's data-store
// binding (DataSource.MarkupString). No UI renders or data store resolves.
void n_UILabelSetValue(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    std::string text = vm.get_str(f);
    vm.finish(f);
    (void)r;
    if (self && self->props) {
        Property* p = class_prop(self, "DataSource");
        if (p && p->pk == PropKind::Struct && p->ref) {
            if (Property* m = static_cast<Struct*>(p->ref)->find_prop(names().make("MarkupString"))) {
                if (m->pk == PropKind::Str)
                    str_set(*reinterpret_cast<ScriptArray*>(self->props + p->offset + m->offset), text);
            }
        }
    }
    log_once(vm, "Engine.UILabel.SetValue",
             "the text is stored in the label's data-store binding; no UI renders and no data store "
             "resolves it");
}

// ATerrain::execGetLayerAlpha (SUB_824EFEB0): one alpha per terrain layer —
// the layer's alpha map sampled at Loc (ATerrain::Alpha: the byte at the
// clamped heightmap vertex divided by 255, 0 when the layer's AlphaMapIndex
// is INDEX_NONE). The alpha maps are the cooked export's native tail
// (ATerrain::Serialize writes them after Heights/InfoData), read on demand.
int32_t nearest_terrain_vertex(float coordinate, int32_t vertex_count) {
    // Clamp before converting so even invalid or extremely distant inputs
    // stay in the integer domain. UE3 appRound rounds half up.
    if (!(coordinate > 0.f)) return 0;
    const int32_t last = vertex_count - 1;
    return coordinate >= float(last) ? last : ue_round(coordinate);
}

void n_GetLayerAlpha(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Vec3 loc{};
    vm.get_struct(f, &loc, sizeof loc);
    ScriptArray tmp{};
    Property* out_prop = nullptr;
    uint8_t* out = vm.get_ref(f, reinterpret_cast<uint8_t*>(&tmp), &out_prop);
    vm.finish(f);
    (void)r;
    World& w = W(vm, f);
    // The Layers array and each layer's AlphaMapIndex.
    Property* layers_prop = self && self->cls ? self->cls->find_prop(names().make("Layers")) : nullptr;
    ScriptArray* layers = layers_prop && layers_prop->pk == PropKind::Array && self && self->props
                              ? reinterpret_cast<ScriptArray*>(self->props + layers_prop->offset)
                              : nullptr;
    Property* layers_inner = layers_prop ? prop_inner(layers_prop) : nullptr;
    Struct* layer_struct = layers_inner && layers_inner->ref ? static_cast<Struct*>(layers_inner->ref) : nullptr;
    Property* ami = layer_struct ? layer_struct->find_prop(names().make("AlphaMapIndex")) : nullptr;
    const bool have_ami = ami && ami->pk == PropKind::Int && ami->elem_size == 4 && layers_inner;
    const int32_t layers_n = layers ? layers->num : 0;
    const int32_t les = layers_inner ? layers_inner->elem_size : 0;
    // The cooked alpha maps from this export's native tail.
    TerrainAlphaMaps alpha;
    const bool have_maps = self && read_terrain_alpha_maps(self, &alpha);
    if (self && !have_maps)
        log_once(vm, "Engine.Terrain.GetLayerAlpha",
                 "this terrain export has no readable cooked alpha-map tail, so every layer "
                 "reports alpha 0, as ATerrain::Alpha returns without an alpha map");
    int32_t gx = 0, gy = 0;
    if (have_maps) {
        const Vec3 origin = w.get_vec(self, "Location");
        const Vec3 pivot = w.get_vec(self, "PrePivot");
        const Rot3 rotation = w.get_rot(self, "Rotation");
        const Vec3 scale3d = w.get_vec(self, "DrawScale3D");
        const float scale = w.get_float(self, "DrawScale");
        const float sx = scale * scale3d.x;
        const float sy = scale * scale3d.y;
        const Vec3 delta{loc.x - origin.x, loc.y - origin.y, loc.z - origin.z};
        float x[3], y[3], z[3];
        rot_axes(rotation.pitch, rotation.yaw, rotation.roll, x, y, z);
        const float rotated_x = delta.x * x[0] + delta.y * x[1] + delta.z * x[2];
        const float rotated_y = delta.x * y[0] + delta.y * y[1] + delta.z * y[2];
        const float local_x = sx != 0.f ? rotated_x / sx + pivot.x : 0.f;
        const float local_y = sy != 0.f ? rotated_y / sy + pivot.y : 0.f;
        gx = nearest_terrain_vertex(local_x, alpha.num_vertices_x);
        gy = nearest_terrain_vertex(local_y, alpha.num_vertices_y);
    }
    if (out && out_prop && out_prop->pk == PropKind::Array) {
        Property* einner = prop_inner(out_prop);
        if (einner && einner->pk == PropKind::Float && einner->elem_size == 4) {
            auto* arr = reinterpret_cast<ScriptArray*>(out);
            array_resize(*arr, layers_n, 4);
            for (int32_t i = 0; i < layers_n; ++i) {
                float value = 0.f;
                if (have_ami && have_maps && layers && layers->data && ami) {
                    int32_t idx = -1;
                    std::memcpy(&idx, static_cast<uint8_t*>(layers->data) + size_t(i) * size_t(les) +
                                         size_t(ami->offset), 4);
                    if (idx >= 0 && idx < int32_t(alpha.maps.size()))
                        value = float(alpha.maps[size_t(idx)][size_t(gy) * size_t(alpha.num_vertices_x) +
                                                              size_t(gx)]) / 255.f;
                }
                std::memcpy(static_cast<uint8_t*>(arr->data) + size_t(i) * 4, &value, 4);
            }
        }
    }
    // get_ref deep-copies a non-empty out array into tmp; free that copy.
    array_free(tmp);
}

#define NATIVE_CASE(path, fn) {path, fn}

}  // namespace

void tick_camera_anims(World& world, Object* camera, float dt) {
    recycle_finished_camera_anims(world, camera, dt);
}

void for_each_emitter_instance_slot(
    Object* component, const std::function<void(int32_t, uint32_t, int32_t)>& kill) {
    Property* p = component && component->props ? class_prop(component, "EmitterInstances") : nullptr;
    if (!p || p->pk != PropKind::Array) return;
    Property* inner = prop_inner(p);
    const int32_t size = inner ? inner->elem_size : 0;
    if (size != int32_t(sizeof(uint32_t))) return;
    const auto* slots = reinterpret_cast<const ScriptArray*>(component->props + p->offset);
    for (int32_t i = 0; i < slots->num; ++i) {
        uint32_t instance = 0;
        std::memcpy(&instance, static_cast<const uint8_t*>(slots->data) + size_t(i) * size,
                    sizeof instance);
        if (instance) kill(i, instance, 0);
    }
}

ForceTranslucencyProxy force_translucency_proxy(bool enabled, float current, float target, float duration) {
    ForceTranslucencyProxy proxy{0.f, current, target, true};
    if (enabled) {
        if (duration > 0.0001f) proxy.rate = (target - current) / duration;
        else proxy.current = target;
    } else if (current < 0.9999f && duration > 0.0001f) {
        proxy.rate = (target - current) / duration;
    } else {
        proxy.current = 1.f;
        proxy.fade = false;
    }
    return proxy;
}

bool primitive_enable_force_translucency(World& w, Object* component, bool enabled, float alpha, float duration,
                                         int32_t sort_priority, bool camera) {
    if (!component || !w.prop_of(component, "bForceTranslucency")) return false;
    // Retail 0x823FC200 refuses a request equal to the current state or a
    // component without an attached owner, keeping its parameters. The host
    // does not maintain bAttached on spawned actors' components, so the owner
    // test is Owner alone.
    if (w.get_bool(component, "bForceTranslucency") == enabled || !w.get_object(component, "Owner")) return false;
    const float target = enabled ? alpha : 1.f;
    w.set_bool(component, "bForceTranslucency", enabled);
    w.set_bool(component, "bCameraForceTranslucency", camera && enabled);
    w.set_float(component, "ForceTranslucencyTargetAlpha", target);
    w.set_float(component, "ForceTranslucencyBlendTime", duration);
    if (enabled) set_int_on(component, "TranslucencySortPriority", sort_priority);
    // The proxy recreation (0x823F90E8) derives the signed rate from the live
    // alpha. The host has no scene proxy; it keeps the rate in
    // ForceTranslucencyBlendSpeed, which no cooked script reads.
    const auto proxy = force_translucency_proxy(enabled, w.get_float(component, "ForceTranslucencyAlpha"), target,
                                                duration);
    w.set_float(component, "ForceTranslucencyAlpha", proxy.current);
    w.set_float(component, "ForceTranslucencyBlendSpeed", proxy.rate);
    w.note_once("EnableForceTranslucency: host records component state without a translucency renderer");
    return true;
}

bool actor_set_physics(World& w, Object* actor, uint8_t physics) {
    if (!actor || !w.is_live(actor)) return false;
    if (get_byte(w, actor, "Physics", 0) == physics) return false;
    set_byte(w, actor, "Physics", physics);
    if (Object* volume = get_obj_ref(w, actor, "PhysicsVolume"))
        w.event(volume, "PhysicsChangedFor", fill_first_object_parm, &actor);
    return true;
}

void activate_particle_component(Object* component, Object* particle) {
    particle_set_template(component, particle);
    particle_activate(component, false);
}

void register_engine_actor_natives(Vm& vm, World& world) {
#ifdef AMR_HOST_NAVIGATION
    register_weapon_melee_natives(vm);
#endif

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
        NATIVE_CASE("Engine.PortalTeleporter.TransformVectorDir", n_TransformPortalDirection),
        NATIVE_CASE("Engine.PortalTeleporter.TransformHitLocation", n_TransformPortalHit),
        NATIVE_CASE("Engine.Actor.Move", n_Move),
        NATIVE_CASE("Engine.Actor.SetPhysics", n_SetPhysics),
        NATIVE_CASE("Engine.Actor.GetGravityZ", n_GetGravityZ),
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
#ifdef AMR_HOST_NAVIGATION
        NATIVE_CASE("Engine.PhysicsAsset.DetectAABBHitGround", n_DetectAABBHitGround),
        NATIVE_CASE("AliceGame.AlicePawn.GetCurrentAttackTargetActor", n_GetCurrentAttackTargetActor),
        NATIVE_CASE("AliceGame.AlicePawn.IsShieldBlocking", n_IsShieldBlocking),
        NATIVE_CASE("AliceGame.AlicePawn.ActivateShieldBlocking", n_ActivateShieldBlocking),
        NATIVE_CASE("AliceGame.AlicePawn.EnableTranslateIK", n_EnableTranslateIK),
        NATIVE_CASE("AliceGame.AliceGamePawn.EnableCollision", n_EnableAliceCollision),
        NATIVE_CASE("AliceGame.GameBreakableActor.IsValidDamageType", n_IsValidBreakableDamageType),
        NATIVE_CASE("AliceGame.AliceGameKynapsePawn.EnableKynapsePawnPhysicalAssetCollision",
                    n_EnableKynapsePawnPhysicalAssetCollision),
        NATIVE_CASE("AliceGame.AlicePawn.CanUnShrinking", n_CanUnShrinking),
        NATIVE_CASE("AliceGame.AliceGamePawn.IsDoingRangeBlendSpecialMove", n_IsDoingRangeBlendSpecialMove),
        NATIVE_CASE("AliceGame.AlicePawn.EnableAirControl", n_EnableAirControl),
        NATIVE_CASE("AliceGame.AliceGamePawn.IsDoingComboBlendSpecialMove", n_IsDoingComboBlendSpecialMove),
        NATIVE_CASE("AliceGame.AliceGamePawn.IsDoingSpecialMove", n_IsDoingSpecialMove),
#endif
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
        NATIVE_CASE("Engine.PrimitiveComponent.SetScale", n_SetScale),
        NATIVE_CASE("Engine.PrimitiveComponent.SetAbsolute", n_SetAbsolute),
        NATIVE_CASE("Engine.PrimitiveComponent.SetDepthPriorityGroup", n_SetDepthPriorityGroup),
        NATIVE_CASE("Engine.PointLightComponent.SetTranslation", n_PointLightSetTranslation),
        NATIVE_CASE("AliceGame.AliceExplosionLight.SetTemplate", n_ExplosionLightSetTemplate),
        NATIVE_CASE("AliceGame.AliceExplosionLight.ResetLight", n_ExplosionLightReset),
        NATIVE_CASE("AliceGame.AliceParticleSystemComponent.SetFOV", n_SetParticleFov),
        NATIVE_CASE("AliceGame.AliceGameWeaponBase.GetWeaponMesh", n_GetWeaponMesh),
        NATIVE_CASE("Engine.Actor.GetTargetLocation", n_GetActorTargetLocation),
        NATIVE_CASE("AliceGame.AliceGameWeapon.ResetProjectileInitPara", n_ResetProjectileInitPara),
        NATIVE_CASE("AliceGame.EyeStaff.ResetProjectileInitPara", n_EyeStaffResetProjectileInitPara),
        NATIVE_CASE("Engine.PrimitiveComponent.SetScale3D", n_SetScale3D),
        NATIVE_CASE("Engine.Pawn.IsHumanControlled", n_IsHumanControlled),
        NATIVE_CASE("Engine.SkeletalMeshComponent.AttachComponent", n_AttachComponent),
#ifdef AMR_HOST_NAVIGATION
        NATIVE_CASE("Engine.SkeletalMeshComponent.AttachComponentToSocket", n_AttachComponentToSocket),
        NATIVE_CASE("Engine.SkeletalMeshComponent.DetachComponent", n_DetachSkeletalComponent),
#endif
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
#ifdef AMR_HOST_NAVIGATION
        NATIVE_CASE("AliceGame.AlicePawn.LoadWonderlandDressPackage", n_LoadWonderlandDressPackage),
#endif
        NATIVE_CASE("AliceGame.AliceGameEngine.GetAliceKeys", n_GetAliceKeys),
        NATIVE_CASE("AliceGame.AliceGameEngine.GetAliceKeyIndex", n_GetAliceKeyIndex),
        NATIVE_CASE("Engine.FaceFXAsset.MountFaceFXAnimSet", n_MountFaceFXAnimSet),
        NATIVE_CASE("Engine.Actor.EnableForceTranslucency", n_EnableForceTranslucency),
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
#ifdef AMR_HOST_NAVIGATION
        NATIVE_CASE("Engine.PlayerController.ConsoleCommand", n_PlayerConsoleCommand),
#endif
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
        NATIVE_CASE("Engine.ParticleSystemComponent.KillParticlesForced", n_ParticleKillParticlesForced),
        NATIVE_CASE("Engine.ParticleSystemComponent.SetTemplate", n_ParticleSetTemplate),
        NATIVE_CASE("Engine.ParticleSystemComponent.SetLODLevel", n_ParticleSetLod),
        NATIVE_CASE("Engine.ParticleSystemComponent.SetVectorParameter", n_ParticleSetVector),
        NATIVE_CASE("Engine.ParticleSystemComponent.SetColorParameter", n_ParticleSetColor),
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
#ifdef AMR_HOST_NAVIGATION
        NATIVE_CASE("Engine.SkeletalMeshComponent.SetPhysicsAsset", n_SetPhysicsAsset),
        NATIVE_CASE("Engine.PrimitiveComponent.InitRBPhys", n_InitRBPhys),
        NATIVE_CASE("Engine.PrimitiveComponent.EnableForceTranslucency", n_PrimitiveForceTranslucency),
        NATIVE_CASE("AliceGame.AliceGamePawn.StopAllConfigAnim", n_StopAllConfigAnim),
#endif
        NATIVE_CASE("Engine.MaterialInstanceConstant.SetScalarParameterValue",
                    n_MICSetScalarParameterValue),
        NATIVE_CASE("Engine.MaterialInstanceTimeVarying.SetScalarParameterValue",
                    n_MITVSetScalarParameterValue),
        NATIVE_CASE("Engine.MaterialInstance.SetScalarParameterValue",
                    n_MISetScalarParameterValue),
        NATIVE_CASE("Engine.DecalComponent.SetDecalMaterial", n_SetDecalMaterial),
        NATIVE_CASE("Engine.DecalComponent.ResetToDefaults", n_DecalResetToDefaults),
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
        NATIVE_CASE("Engine.Actor.AutonomousPhysics", n_AutonomousPhysics),
        NATIVE_CASE("Engine.Actor.ComponentList", n_ComponentList),
        NATIVE_CASE("Engine.Actor.DrawDebugBox", n_DrawDebugBox),
        NATIVE_CASE("Engine.Actor.DrawDebugCone", n_DrawDebugCone),
        NATIVE_CASE("Engine.Actor.DrawDebugCylinder", n_DrawDebugCylinder),
        NATIVE_CASE("Engine.Actor.DrawDebugLine", n_DrawDebugLine),
        NATIVE_CASE("Engine.Actor.IsPlayerOwned", n_IsPlayerOwned),
        NATIVE_CASE("Engine.Actor.SetNetUpdateTime", n_SetNetUpdateTime),
        NATIVE_CASE("Engine.ActorComponent.DetachFromAny", n_DetachFromAny),
        NATIVE_CASE("Engine.Camera.PlayCameraAnim", n_PlayCameraAnim),
        NATIVE_CASE("Engine.Camera.StopCameraAnim", n_StopCameraAnim),
        NATIVE_CASE("Engine.ClothComponent.DeleteSimulator", n_ClothDeleteSimulator),
        NATIVE_CASE("Engine.EmitterCameraLensEffectBase.UpdateLocation", n_LensUpdateLocation),
        NATIVE_CASE("Engine.Engine.IsEditor", n_IsEditor),
        NATIVE_CASE("Engine.Pawn.GetPawnViewLocation", n_GetPawnViewLocation),
        NATIVE_CASE("Engine.Weapon.GetPhysicalFireStartLoc", n_GetPhysicalFireStartLoc),
        NATIVE_CASE("Engine.Pawn.GetViewRotation", n_GetViewRotation),
        NATIVE_CASE("Engine.Pawn.IsPlayerPawn", n_IsPlayerPawn),
        NATIVE_CASE("Engine.Pawn.SetRootMotionInterpCurrentTime", n_SetRootMotionInterpCurrentTime),
        NATIVE_CASE("Engine.PhysicsAssetInstance.GetTotalMassBelowBone", n_GetTotalMassBelowBone),
        NATIVE_CASE("Engine.PhysicsAssetInstance.SetAllMotorsAngularDriveParams",
                    n_SetAllMotorsAngularDriveParams),
        NATIVE_CASE("Engine.PhysicsAssetInstance.SetAllMotorsAngularPositionDrive",
                    n_SetAllMotorsAngularPositionDrive),
        NATIVE_CASE("Engine.PhysicsAssetInstance.SetNamedBodiesFixed", n_SetNamedBodiesFixed),
        NATIVE_CASE("Engine.PhysicsAssetInstance.SetNamedRBBoneSprings", n_SetNamedRBBoneSprings),
        NATIVE_CASE("Engine.PlayerController.GetViewTarget", n_GetViewTarget),
        NATIVE_CASE("Engine.PrimitiveComponent.AddImpulse", n_PrimitiveAddImpulse),
        NATIVE_CASE("Engine.PrimitiveComponent.SetCullDistance", n_SetCullDistance),
        NATIVE_CASE("Engine.PrimitiveComponent.SetRBChannel", n_SetRBChannel),
        NATIVE_CASE("Engine.PrimitiveComponent.SetRBCollidesWithChannel",
                    n_SetRBCollidesWithChannel),
        NATIVE_CASE("Engine.PrimitiveComponent.WakeRigidBody", n_WakeRigidBody),
        NATIVE_CASE("Engine.RB_BodyInstance.EnableBoneSpring", n_EnableBoneSpring),
        NATIVE_CASE("Engine.SkeletalMeshComponent.FindBodyInstanceNamed", n_FindBodyInstanceNamed),
        NATIVE_CASE("Engine.UILabel.SetValue", n_UILabelSetValue),
        NATIVE_CASE("Engine.Terrain.GetLayerAlpha", n_GetLayerAlpha),
    };
    for (const Entry& e : table)
        if (!vm.register_native(e.path, e.fn))
            vm.log().push_back(std::string("engine native not found: ") + e.path);
}

}  // namespace amr
