// Native glue for the cooked Alice camera.
#include "player.h"
#include "props.h"
#include "movement.h"
#include "actor_collision.h"
#include "world.h"
#include "linker.h"
#include <cstring>
#include <map>
#include <vector>
namespace amr {
namespace {
// SUB_82AAF830 exposes the trace outputs; the cooked PreventCameraPenetration
// owns the closest threshold, +3 normal offset and Alice hide/translucency rule.
void penetration_check(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    uint8_t loc_temp[16]{}, norm_temp[16]{}, info_temp[256]{};
    Property *lp = nullptr, *np = nullptr, *ip = nullptr;
    uint8_t* loc = vm.get_ref(f, loc_temp, &lp);
    uint8_t* norm = vm.get_ref(f, norm_temp, &np);
    Vec3 camera{}, target{}, extent{};
    vm.get_struct(f, &camera, sizeof camera);
    vm.get_struct(f, &target, sizeof target);
    const bool actors = vm.get_bool(f);
    vm.get_struct(f, &extent, sizeof extent);
    vm.get_int(f); // ExtraTraceFlags: world + actors; no complex materials.
    uint8_t* info = vm.get_ref(f, info_temp, &ip);
    vm.get_float(f);
    vm.get_float(f);
    vm.get_float(f); // force-translucency blend
    vm.finish(f);
    SweepHit hit;
    CollisionWorld* cw = collision_world();
    bool found = cw && cw->line_trace(target, camera, extent, &hit);
    if (actors) {
        Object* pc = vm.world->get_object(self, "PCOwner");
        Object* pawn = vm.world->get_object(pc, "Pawn");
        CollisionHit other;
        if (actor_trace(*vm.world, pawn, target, camera, extent, false, &other) &&
            (!found || other.time < hit.time)) { hit = other; found = true; }
    }
    Vec3 position = found ? hit.location : camera;
    Vec3 normal = found ? hit.normal : Vec3{};
    if (loc) std::memcpy(loc, &position, sizeof position);
    if (norm) std::memcpy(norm, &normal, sizeof normal);
    if (info && ip && ip->ref) {
        std::memset(info, 0, ip->size());
        Struct* type = static_cast<Struct*>(ip->ref);
        if (found) {
            if (auto* p = type->find_prop(names().make("Actor")))
                std::memcpy(info + p->offset, &hit.actor, sizeof hit.actor);
            if (auto* p = type->find_prop(names().make("Component")))
                std::memcpy(info + p->offset, &hit.component, sizeof hit.component);
        }
    }
    Object* actor = found ? hit.actor : nullptr;
    if (out) std::memcpy(out, &actor, sizeof actor);
    vm.world->note_once("live camera: penetration uses the shared world/actor primitives; complex materials and obstruction translucency fades are not simulated");
}
struct Preset { std::vector<uint8_t> bytes; const uint8_t* identity = nullptr; };
struct Presets { Preset ability, preset; };
std::map<Object*, Presets> presets;
void put_bool(uint8_t* out, bool yes) {
    const uint32_t value = yes;
    if (out) std::memcpy(out, &value, sizeof value);
}
void preset_operation(Vm& vm, Frame& f, Object* self, uint8_t* out, bool ability, int op) {
    if (op == 3) {
        vm.finish(f);
        auto it = presets.find(self);
        if (it != presets.end()) (ability ? it->second.ability : it->second.preset) = {};
        return;
    }
    uint8_t temp[2048]{}; Property* prop = nullptr;
    uint8_t* value = vm.get_ref(f, temp, &prop);
    vm.finish(f);
    const auto* record_type = static_cast<Struct*>(
        vm.linker().find("AliceGame.AlicePawn.AliceCameraProperties", "ScriptStruct"));
    if (!record_type || !value || (prop && prop_struct_type(prop) != record_type)) {
        put_bool(out, false);
        return;
    }
    const size_t size = size_t(record_type->props_size);
    if (op == 0) { // Set: ACP is an input reference, never an output to clear.
        Preset& state = ability ? presets[self].ability : presets[self].preset;
        state.bytes.assign(value, value + size);
        // A cooked out parameter can alias a persistent pawn record. A native
        // parameter buffer or script local can be reused by an unrelated call.
        state.identity = ability && !f.parm_buffer && self && self->props &&
            uintptr_t(value) >= uintptr_t(self->props) &&
            uintptr_t(value) - uintptr_t(self->props) + size <= size_t(self->cls->props_size)
            ? value : nullptr;
        return;
    }
    auto it = presets.find(self);
    if (it == presets.end()) { put_bool(out, false); return; }
    const Preset& state = ability ? it->second.ability : it->second.preset;
    const uint8_t* current_record = state.identity ? state.identity : state.bytes.data();
    if (op == 1) { // Get: copy only when a current preset exists.
        bool have = state.bytes.size() == size;
        if (have && value != current_record) std::memmove(value, current_record, size);
        put_bool(out, have);
    } else { // Is: cooked CameraID distinguishes the named ability presets.
        Property* id = record_type->find_prop(names().make("CameraID"));
        bool same = state.identity == value && value != temp;
        if (!same && state.bytes.size() == size && id) {
            int32_t incoming = -1, current = -1;
            std::memcpy(&incoming, value + id->offset, sizeof incoming);
            std::memcpy(&current, current_record + id->offset, sizeof current);
            same = incoming >= 0 && incoming == current;
        }
        put_bool(out, same);
    }
}
void set_ability(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    preset_operation(vm, f, self, out, true, 0);
}
void get_ability(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    preset_operation(vm, f, self, out, true, 1);
}
void is_ability(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    preset_operation(vm, f, self, out, true, 2);
}
void clear_ability(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    preset_operation(vm, f, self, out, true, 3);
}
void set_preset(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    preset_operation(vm, f, self, out, false, 0);
}
void get_preset(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    preset_operation(vm, f, self, out, false, 1);
}
void clear_preset(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    preset_operation(vm, f, self, out, false, 3);
}
void adjust_fov(Vm& vm, Frame& f, Object*, uint8_t* out) {
    const float fov = vm.get_float(f); vm.get_object(f); vm.finish(f);
    // SUB_829DF178 -> SUB_829DFB68: adjustment is for split viewports.
    // This runtime has one local player and one full surface.
    if (out) std::memcpy(out, &fov, 4);
}
void cache_target_base(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* base = vm.get_object(f); vm.finish(f);
    vm.world->set_object(self, "LastTargetBase", base);
    vm.world->note_once("live camera: target base identity is cached; moving-base camera transforms are not simulated");
}
void player_update_camera(Vm& vm, Frame& f, Object*, uint8_t*) {
    Object* pawn = vm.get_object(f);
    vm.get_object(f);
    vm.get_float(f);
    uint8_t temp[512]{};
    Property* vt = nullptr;
    vm.get_ref(f, temp, &vt);
    vm.finish(f);
    // This cooked UpdateCamera invokes the native even after CalcCamera has
    // produced the pawn view. Preserve that view for the bounded Alice path;
    // never pretend to supply the generic native camera for another target.
    Class* alice = vm.linker().find_class("AliceGame.AlicePawn");
    if (!pawn || !alice || !pawn->is_a(alice) || !vt)
        vm.fail(&f, "generic third-person camera solver is not implemented");
    vm.world->note_once("live camera: preserve AlicePawn.CalcCamera POV; the generic GameThirdPersonCamera native solver is not simulated");
}
void apply_modifiers(Vm& vm, Frame& f, Object*, uint8_t*) {
    vm.get_float(f);
    uint8_t temp[128]{}; vm.get_ref(f, temp);
    vm.finish(f);
    vm.world->note_once("live camera: native post-process/shake modifiers are not simulated; pawn CalcCamera and scripted rotation/penetration remain active");
}
void pawn_view_rotation(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    vm.finish(f);
    Object* pc = vm.world->get_object(self, "Controller");
    Rot3 rot = vm.world->get_rot(pc ? pc : self, "Rotation");
    if (out) std::memcpy(out, &rot, sizeof rot);
}
void pawn_view_location(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    vm.finish(f);
    Vec3 loc = vm.world->get_vec(self, "Location");
    loc.z += vm.world->get_float(self, "EyeHeight");
    if (out) std::memcpy(out, &loc, sizeof loc);
}
void check_view_target(Vm& vm, Frame& f, Object*, uint8_t*) {
    uint8_t temp[512]{};
    Property* prop = nullptr;
    uint8_t* vt = vm.get_ref(f, temp, &prop);
    vm.finish(f);
    if (!prop || !prop->ref) return;
    Property* target = static_cast<Struct*>(prop->ref)->find_prop(names().make("Target"));
    if (!target) return;
    Object* actor = nullptr;
    std::memcpy(&actor, vt + target->offset, sizeof actor);
    if (!vm.world->is_live(actor)) vm.fail(&f, "live camera has no valid view target");
}
}
void register_ability_camera_natives(Vm& vm) {
    presets.clear();
    vm.register_native("AliceGame.AlicePawn.SetCurAbilityCamera", set_ability);
    vm.register_native("AliceGame.AlicePawn.GetCurAbilityCamera", get_ability);
    vm.register_native("AliceGame.AlicePawn.IsCurAbilityCamera", is_ability);
    vm.register_native("AliceGame.AlicePawn.SetCurAbilityCameraNull", clear_ability);
    vm.register_native("AliceGame.AlicePawn.SetCurCameraPreset", set_preset);
    vm.register_native("AliceGame.AlicePawn.GetCurCameraPreset", get_preset);
    vm.register_native("AliceGame.AlicePawn.SetCurCameraPresetNull", clear_preset);
}
void register_live_camera_natives(Vm& vm) {
    vm.register_native("Engine.Camera.CheckViewTarget", check_view_target);
    vm.register_native("AliceGame.AlicePlayerCamera.CameraPenetrationCheck", penetration_check);
    vm.register_native("Engine.Camera.ApplyCameraModifiers", apply_modifiers);
    vm.register_native("GameFramework.GamePlayerCamera.AdjustFOVForViewport", adjust_fov);
    vm.register_native("GameFramework.GamePlayerCamera.CacheLastTargetBaseInfo", cache_target_base);
    vm.register_native("GameFramework.GameThirdPersonCamera.PlayerUpdateCamera", player_update_camera);
    register_ability_camera_natives(vm);
    vm.register_native("Engine.Pawn.GetPawnViewLocation", pawn_view_location);
    vm.register_native("Engine.Pawn.GetViewRotation", pawn_view_rotation);
}
}
