#include "me_sp01.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <set>
#include <stdexcept>
#include <utility>

#include "actor_collision.h"
#include "animtree.h"
#include "audio_runtime.h"
#include "kismet.h"
#include "me_placement.h"
#include "natives_engine.h"
#include "props.h"
#include "ue_math.h"

namespace amr::sp01 {
namespace {
// PC startup bindings from me_world.cpp are private to its SP00 loader.
// Keep the same wrappers here until the two loaders share a registration API.
void from_rotator(Vm& vm, Frame& f, Object*, uint8_t* result) {
    Rot3 angles{};
    vm.get_struct(f, &angles, sizeof angles);
    vm.finish(f);
    // PC 0x01147d10 constructs a rotation matrix, then an XYZW quaternion.
    static_assert(sizeof(Quat) == 16);
    const Quat value = quat_from_rot(angles);
    if (result) std::memcpy(result, &value, sizeof value);
}

void online_subsystem(Vm& vm, Frame& f, Object*, uint8_t* result) {
    vm.finish(f);
    if (!vm.world) vm.fail(&f, "missing game world for online subsystem query");
    auto* engine = vm.world->game_engine();
    auto* value = vm.world->get_object(engine, "OnlineSubsystem");
    if (result) std::memcpy(result, &value, sizeof value);
}

void physx_enhanced(Vm& vm, Frame& f, Object*, uint8_t* result) {
    vm.finish(f);
    // 0x00eedf10 returns the hardware PhysX flag. Our CPU collision provider
    // does not implement the optional accelerated PC effects backend.
    const uint32_t available = 0;
    if (result) std::memcpy(result, &available, sizeof available);
}

MeNativeState& state(Vm& vm, Frame& f) {
    if (!vm.me_state) vm.fail(&f, "no active PC session");
    return *vm.me_state;
}

// The PC wrappers at 0x01198690/0x01198700 store/load the same pointer
// (0x020553d0). Keep the script-selected service local to its owning VM.
void set_ts(Vm& vm, Frame& f, Object*, uint8_t*) {
    auto* system = vm.get_object(f);
    vm.finish(f);
    state(vm, f).ts_system = system;
}

void get_ts(Vm& vm, Frame& f, Object*, uint8_t* result) {
    vm.finish(f);
    auto* system = state(vm, f).ts_system;
    if (result) std::memcpy(result, &system, sizeof system);
}

template<bool MeNativeState::Tilt::*option>
void tilt_option(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const bool requested = vm.get_bool(f);
    vm.finish(f);
    state(vm, f).tilt[self].*option = requested;
}

void tilt_active(Vm& vm, Frame& f, Object*, uint8_t* result) {
    vm.finish(f);
    // The current input path supplies SceCtrl axes, not SceMotion samples.
    const uint32_t active = 0;
    if (result) std::memcpy(result, &active, sizeof active);
}

void activate_tilt(Vm& vm, Frame& f, Object*, uint8_t*) {
    const bool enabled = vm.get_bool(f);
    vm.finish(f);
    if (enabled) vm.fail(&f, "tilt activation requested without a motion provider");
}

void check_view_target(Vm& vm, Frame& f, Object* self, uint8_t*) {
    uint8_t scratch[512]{};
    Property* ref = nullptr;
    auto* value = vm.get_ref(f, scratch, &ref);
    vm.finish(f);
    auto* type = ref && ref->pk == PropKind::Struct ? prop_struct_type(ref) : nullptr;
    auto* target = type ? type->find_prop(names().make("Target")) : nullptr;
    if (!value || !target || target->pk != PropKind::Object || !vm.world)
        vm.fail(&f, "expected Camera.TViewTarget by reference");
    auto& world = *vm.world;
    auto* controller = world.get_object(self, "PCOwner");
    Object* actor = nullptr;
    std::memcpy(&actor, value + target->offset, sizeof actor);
    // Same offline fallback as PlayerController.GetViewTarget. During the
    // first camera update the owner has not yet possessed a pawn.
    if (!world.is_live(actor)) {
        auto* pawn = world.get_object(controller, "Pawn");
        actor = world.is_live(pawn) ? pawn : controller;
        if (!world.is_live(actor)) vm.fail(&f, "no live camera owner or target");
        std::memcpy(value + target->offset, &actor, sizeof actor);
    }
    auto* current = world.prop_of(self, "ViewTarget");
    if (current && self->props && value == self->props + current->offset)
        world.set_object(controller, "ViewTarget", actor);
}

void set_audio_group_volume(Vm& vm, Frame& f, Object*, uint8_t*) {
    const auto group = vm.get_name(f);
    const float gain = vm.get_float(f);
    vm.finish(f);
    // PC 0x00fa2e30 forwards the group and gain to the current audio device.
    // Updating mixer settings does not make an unconfigured backend ready.
    if (auto* audio = audio_instance(vm)) audio->set_group_volume(names().str(group), gain);
}

void stop_sounds(Vm& vm, Frame& f, Object*, uint8_t*) {
    const float fade = vm.get_float(f);
    const auto group = vm.get_name(f);
    vm.finish(f);
    if (auto* audio = audio_instance(vm)) audio->stop_group(group, fade);
}

void set_near_clip(Vm& vm, Frame& f, Object*, uint8_t*) {
    const float value = vm.get_float(f);
    vm.finish(f);
    state(vm, f).near_clip = value;
}

void modified_post(Vm& vm, Frame& f, Object* info, uint8_t* result) {
    vm.finish(f);
    if (!result) return;
    auto* base = vm.world->prop_of(info, "DefaultPostProcessSettings");
    auto* pc = vm.world->prop_of(info, "DefaultPostProcessSettingsModifierPC");
    auto* settings = prop_struct_type(base);
    auto* modifier = prop_struct_type(pc);
    if (!settings || !modifier) vm.fail(&f, "missing PC post-process settings");
    const auto* src = info->props + base->offset;
    const auto* changes = info->props + pc->offset;
    struct_copy(settings, result, src);
    // GOG 0x00c0f820: offsets are additive; the 16 RGB slopes have
    // identity 1 rather than 0. Never accumulate changes on WorldInfo.
    auto add = [](uint8_t* dst, const uint8_t* delta, int count, float identity) {
        for (int i = 0; i < count; ++i) {
            float a, b;
            std::memcpy(&a, dst + i*4, 4);
            std::memcpy(&b, delta + i*4, 4);
            a = a + b - identity;
            std::memcpy(dst + i*4, &a, 4);
        }
    };
    for (auto* p : modifier->all_props) {
        auto* target = settings->find_prop(p->name);
        if (!target || target->pk != p->pk || target->size() != p->size())
            vm.fail(&f, "invalid PC post-process modifier: " + names().str(p->name));
        auto* dst = result + target->offset;
        const auto* delta = changes + p->offset;
        if (p->name == names().make("Curves")) {
            auto* curve = prop_struct_type(p);
            if (!curve || curve != prop_struct_type(target)) vm.fail(&f, "incompatible curve types");
            for (const char* name : {"Ms", "Bs"}) {
                auto* part = curve->find_prop(names().make(name));
                if (!part || part->size() < 16 * 12) vm.fail(&f, "invalid PC color curves");
                add(dst + part->offset, delta + part->offset, 16*3, name[0] == 'M' ? 1.f : 0.f);
            }
        } else if (p->pk == PropKind::Float || (p->pk == PropKind::Struct && p->size() == 12)) {
            add(dst, delta, p->size()/4, 0.f);
        } else {
            vm.fail(&f, "unknown PC post-process modifier type");
        }
    }
}

void set_sound_mode(Vm& vm, Frame& f, Object*, uint8_t*) {
    const uint8_t mode = vm.get_byte(f);
    const float fade = vm.get_float(f);
    vm.finish(f);
    // 0x011c2980 does not create a device when sound is disabled.
    auto* audio = audio_instance(vm);
    if (!audio || !audio->ready()) return;
    auto& w = *vm.world;
    Object* device = audio->device_object();
    if (!device && !w.event_parms(w.game_engine(), "GetAudioDevice", {},
            [&](Function* fn, const uint8_t* args) {
                std::memcpy(&device, args + fn->return_prop->offset, sizeof device);
            }, true)) vm.fail(&f, "cannot resolve active audio device");
    if (!device) vm.fail(&f, "missing active audio device");
    if (w.get_byte(device, "CurrentMode") == mode) return;
    // The PC device stores absolute double-precision fade endpoints.
    const double start = w.time(), end = start + fade;
    auto* a = w.prop_of(device, "SoundModeStartTime");
    auto* b = w.prop_of(device, "SoundModeEndTime");
    if (!a || !b || a->size() != sizeof start || b->size() != sizeof end)
        vm.fail(&f, "unexpected PC sound mode clock");
    std::memcpy(device->props + a->offset, &start, sizeof start);
    std::memcpy(device->props + b->offset, &end, sizeof end);
    w.set_byte(device, "CurrentMode", mode);
}

Object* resolve_streamed_object(Vm& vm, const std::string& name) {
    Object* value = vm.linker().find(name);
    if (!value) {
        const size_t dot = name.find('.');
        if (Streaming* streaming = streaming_instance(); streaming && dot != std::string::npos) {
            const std::string package = name.substr(0, dot);
            if (streaming->load_asset_package(package)) value = vm.linker().find(name);
        }
    }
    return value;
}

void dynamic_load_object(Vm& vm, Frame& f, Object*, uint8_t* result) {
    const std::string name = vm.get_str(f);
    Object* want = vm.get_object(f);
    const bool may_fail = vm.get_bool(f);
    vm.finish(f);
    Object* value = resolve_streamed_object(vm, name);
    if (value && want && want->kind == ObjKind::Class && !value->is_a(static_cast<Class*>(want)))
        value = nullptr;
    if (!value)
        vm.log().push_back("DynamicLoadObject(" + name + (may_fail ? ", MayFail" : "") +
                           ") -> None after on-demand package loading");
    if (result) std::memcpy(result, &value, sizeof value);
}

// AITemplate.GetClassFromName(string): retail resolves the cooked class
// reference string through the package streamer; identical resolution to
// DynamicLoadObject except the result must be a class.
void td_template_get_class_from_name(Vm& vm, Frame& f, Object*, uint8_t* result) {
    const std::string name = vm.get_str(f);
    vm.finish(f);
    Object* value = resolve_streamed_object(vm, name);
    if (value && value->kind != ObjKind::Class) value = nullptr;
    if (result) std::memcpy(result, &value, sizeof value);
}

// TdAIController's cooked base declarations have no parameter byte-code and
// the PC native lookup entries for these anchor hooks are null. Retail calls
// therefore fall through the empty native body; preserve that no-op instead
// of inventing anchor behaviour the base class does not have.
void empty_no_parm_native(Vm& vm, Frame& f, Object*, uint8_t*) {
    vm.finish(f);
}

// TdBotPawn's PC wrappers are byte-identical virtual forwarders to the same
// implementation pointers used by TdPawn. Reuse the already ported TdPawn
// bodies through their registered native, rather than duplicating movement
// object construction or walking-state selection here.
void forward_td_pawn_native(Vm& vm, Frame& f, Object* self, uint8_t* result,
                            const char* base_path) {
    Object* obj = vm.linker().find(base_path, "Function");
    auto* base_fn = obj && obj->kind == ObjKind::Function ? static_cast<Function*>(obj) : nullptr;
    if (NativeFn implementation = vm.native_of(base_fn)) {
        implementation(vm, f, self, result);
        return;
    }
    vm.fail(&f, std::string("missing base native for TdBotPawn forwarder: ") + base_path);
}

void td_bot_init_move_objects(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    forward_td_pawn_native(vm, f, self, result, "TdGame.TdPawn.InitMoveObjects");
}

void td_bot_update_walking_state(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    forward_td_pawn_native(vm, f, self, result, "TdGame.TdPawn.UpdateWalkingState");
}

int32_t read_int(World& w, Object* object, const char* name) {
    auto* p = w.prop_of(object, name);
    if (!p || p->pk != PropKind::Int || !object || !object->props)
        throw VmError{std::string("unexpected PC int field: ") + name};
    int32_t value = 0;
    std::memcpy(&value, object->props + p->offset, sizeof value);
    return value;
}

void write_int(World& w, Object* object, const char* name, int32_t value) {
    auto* p = w.prop_of(object, name);
    if (!p || p->pk != PropKind::Int || !object || !object->props)
        throw VmError{std::string("unexpected PC int field: ") + name};
    std::memcpy(object->props + p->offset, &value, sizeof value);
}

Property* struct_field(Struct* type, const char* name, PropKind kind) {
    auto* p = type ? type->find_prop(names().make(name)) : nullptr;
    if (!p || p->pk != kind) throw VmError{std::string("unexpected PC struct field: ") + name};
    return p;
}

// PC 0x00cf3270 reads the active child of an AnimNodeSlot and dynamic-casts
// it to AnimNodeSequence. The first child is the default pose, hence the
// strict `index > 0` test in retail.
Object* active_slot_sequence(World& w, Object* slot) {
    if (!slot) return nullptr;
    auto* children_prop = w.prop_of(slot, "Children");
    if (!children_prop || children_prop->pk != PropKind::Array) return nullptr;
    auto* inner = prop_inner(children_prop);
    auto* child_type = inner && inner->pk == PropKind::Struct ? prop_struct_type(inner) : nullptr;
    if (!child_type) return nullptr;
    auto* anim = struct_field(child_type, "Anim", PropKind::Object);
    const int32_t stride = prop_element_stride(inner);
    ScriptArray children{};
    std::memcpy(&children, slot->props + children_prop->offset, sizeof children);
    const int32_t index = read_int(w, slot, "CustomChildIndex");
    if (index <= 0 || index >= children.num || stride <= 0 || !children.data) return nullptr;
    Object* sequence = nullptr;
    const auto* child = static_cast<const uint8_t*>(children.data) + size_t(index) * size_t(stride);
    std::memcpy(&sequence, child + anim->offset, sizeof sequence);
    auto* sequence_class = w.linker().find_class("Engine.AnimNodeSequence");
    if (sequence && sequence_class && !sequence->is_a(sequence_class)) sequence = nullptr;
    return sequence;
}

// PC 0x0120d170, through TdBotPawn's virtual forwarder. A bot is busy
// crouching while its full-body custom slot is playing either direction of
// the crouch transition; it is not a test of the pawn's crouch state itself.
uint32_t busy_crouching(World& w, Object* pawn) {
    if (!pawn) return 0;
    Object* mesh = w.get_object(pawn, "Mesh");
    Object* mesh1p = w.get_object(pawn, "Mesh1p");
    const bool first_person = mesh && mesh == mesh1p;
    Object* slot = w.get_object(pawn, first_person ? "CustomFullBodyNode1p" : "CustomFullBodyNode3p");
    Object* sequence = active_slot_sequence(w, slot);
    uint32_t busy = 0;
    if (sequence && w.get_bool(sequence, "bPlaying")) {
        const Name animation = w.get_name(sequence, "AnimSeqName");
        busy = animation == names().make("CrouchIntoStand") ||
               animation == names().make("StandIntoCrouch");
    }
    return busy;
}

void td_bot_is_busy_crouching(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    vm.finish(f);
    const uint32_t busy = busy_crouching(*vm.world, self);
    if (result) std::memcpy(result, &busy, sizeof busy);
}

// TdAIAnimationController::IsBusyCrouching forwards to its AiPawn (the
// controller is a plain actor owning no mesh of its own).
void td_ai_anim_is_busy_crouching(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    vm.finish(f);
    auto& w = *vm.world;
    const uint32_t busy = busy_crouching(w, w.get_object(self, "AiPawn"));
    if (result) std::memcpy(result, &busy, sizeof busy);
}

float average_speed(World& w, Object* pawn, float duration) {
    const int32_t count = read_int(w, pawn, "ASPollSlots");
    const int32_t cursor = read_int(w, pawn, "ASSlotPointer");
    const float window = w.get_float(pawn, "ASFilterTime");
    if (count <= 0 || count > 4096 || !(window > 0) || cursor < 0 || cursor >= count)
        throw VmError{"invalid TdPawn speed history"};
    auto values = [&](const char* key) {
        auto* p = w.prop_of(pawn, key);
        if (!p || p->pk != PropKind::Array || !prop_inner(p) || prop_inner(p)->pk != PropKind::Float)
            throw VmError{"invalid TdPawn speed array"};
        auto& a = *reinterpret_cast<ScriptArray*>(pawn->props + p->offset);
        if (a.num != count) array_resize(a, count, sizeof(float));
        if (!a.data || a.num != count) throw VmError{"cannot allocate TdPawn speed history"};
        return static_cast<float*>(a.data);
    };
    float* times = values("ASTimeData");
    float* distances = values("ASDistanceData");
    // PC 0x012ba620 sums whole slots backwards from the current cursor. The
    // duration is clamped to the filter window before choosing the slot count.
    const int slots = int(count * std::clamp(duration, 0.f, window) / window);
    float time = 0, distance = 0;
    for (int i = 0, j = cursor; i < slots; ++i, j = j ? j - 1 : count - 1) {
        time += times[j];
        distance += distances[j];
    }
    return time > 0 ? distance / time : 0;
}

int signed_yaw(int yaw) {
    const int wrapped = yaw & 65535;
    return wrapped >= 32768 ? wrapped - 65536 : wrapped;
}

// PC 0x01236220: combine yaw rate and recent average speed into a bounded [0, 1]
// cosine lean curve, guarding against zero dt or unconfigured speed divisors.
void td_bot_update_leaning(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const float dt = vm.get_float(f);
    vm.finish(f);
    auto& w = *vm.world;
    const int32_t old_yaw = read_int(w, self, "OldYaw");
    const int32_t yaw = w.get_rot(self, "Rotation").yaw;
    write_int(w, self, "OldYaw", yaw);
    const float run_speed = w.get_float(self, "AnimationRunSpeed");
    const float max_rot = w.get_float(self, "RotationSpeedForMaxLean");
    if (!(dt > 0.f) || !(run_speed > 0.f) || !(max_rot > 0.f)) {
        w.set_float(self, "CurveSteepness", 0.f);
        return;
    }
    const float yaw_rate = float(signed_yaw(old_yaw - yaw)) / dt;
    const float sign = !(0.f > yaw_rate) ? -1.f : 1.f;
    float magnitude = average_speed(w, self, 0.15f);
    magnitude /= run_speed;
    magnitude /= max_rot;
    magnitude = std::fabs(magnitude * yaw_rate);
    const float curved = std::min(magnitude, 1.f);
    const float curve = (1.f - detmath::cos(curved * 1.5707963705062866f)) * sign;
    w.set_float(self, "CurveSteepness", curve);
}

// PC 0x011eb3f0: preserve the previous non-null move target in OldMoveTarget,
// then replace MoveTarget. It intentionally does not clear the old value when
// the previous target or the new target is None.
void td_ai_set_move_target(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* target = vm.get_object(f);
    vm.finish(f);
    auto& w = *vm.world;
    Object* previous = w.get_object(self, "MoveTarget");
    if (previous) w.set_object(self, "OldMoveTarget", previous);
    w.set_object(self, "MoveTarget", target);
}

// TdWeapon.LOINotify's cooked script stub is empty and its retail native body
// is not published; the notification is incidental to the combat scripts
// (no caller consumes a result), so it is consumed and dropped.
void td_weapon_loi_notify(Vm& vm, Frame& f, Object*, uint8_t*) {
    vm.get_object(f);
    vm.finish(f);
}

// TdPawn.CanDropWeapon's PC exec wrapper only forwards to the virtual at
// vtable+0x448 whose body is not published. Its TossWeapon caller uses it to
// pick the drop position: when true the weapon leaves from the hand joint,
// when false it is left at the pawn's feet. Pawns that die holding a weapon
// (the only retail death path that reaches TossWeapon, since TossWeapon
// returns early without a TdWeapon) take the joint branch, so true is the
// faithful answer for every caller that can reach it.
void td_pawn_can_drop_weapon(Vm& vm, Frame& f, Object*, uint8_t* result) {
    vm.finish(f);
    if (result) put_bool(result, true);
}

// TdBotPawn.SetAnchor is the native anchor setter; retail assigns the pawn's
// navigation anchor and snaps it onto the node. Anchors are not path-followed
// in this runtime, but the assignment itself is scripted state the combat
// reset logic depends on.
void td_bot_set_anchor(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* anchor = vm.get_object(f);
    vm.finish(f);
    vm.world->set_object(self, "Anchor", anchor);
}

// AITeam.RemoveMember is the mirror of the spawn-time member insertion: the
// controller leaves the team's Members array, then the scripted
// OnMemberRemoved event runs (it resets the team once its last member is
// gone). Retail marks it native; the array bookkeeping is the whole body.
void td_ai_team_remove_member(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* controller = vm.get_object(f);
    vm.finish(f);
    auto& w = *vm.world;
    if (Property* members = w.prop_of(self, "Members")) {
        auto* arr = reinterpret_cast<ScriptArray*>(self->props + members->offset);
        constexpr size_t size = sizeof(Object*);
        for (int32_t i = 0; i < arr->num; ++i) {
            Object* entry = nullptr;
            std::memcpy(&entry, static_cast<uint8_t*>(arr->data) + size_t(i) * size, size);
            if (entry != controller) continue;
            uint8_t* slot = static_cast<uint8_t*>(arr->data) + size_t(i) * size;
            std::memmove(slot, slot + size, size_t(arr->num - i - 1) * size);
            array_resize(*arr, arr->num - 1, int32_t(size));
            break;
        }
    }
    w.event_parms(self, "OnMemberRemoved", [&](Function*, uint8_t*) {});
}

// TdAIManager.SetLastSeenLocation is a pure retail native. Its cooked callers
// (AITeam.NoticedEnemy) pass the spotted enemy pawn, and the consumer
// (TdAIController.TestLastKnownLocationVisible) reads the manager's
// LastSeenLocation vector and resets it through CheckedLastSeenLocation, so
// the native records the enemy's current position on the manager and marks
// it unchecked; the optional second parameter is not passed by any caller in
// this cook.
void td_ai_set_last_seen_location(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* enemy = vm.get_object(f);
    Vec3 override_loc{};
    vm.get_struct(f, &override_loc, sizeof override_loc);
    const bool has_override = vm.last_parm_given();
    vm.finish(f);
    auto& w = *vm.world;
    Vec3 loc = override_loc;
    if (!has_override && enemy) loc = w.get_vec(enemy, "Location");
    w.set_vec(self, "LastSeenLocation", loc);
    w.set_bool(self, "CheckedLastSeenLocation", false);
}

// TdAIManager.GetNumberOfFriendsWithinRadius2D is a pure retail native whose
// body is not published. Its only cooked caller (TriggerVO) passes a bot's
// controller, the bot's location and a radius, then compares the count
// against per-voice-over minimum-friend thresholds, so it measures how many
// AI allies stand near the speaker. Mirror's Edge fields a single hostile
// faction per encounter, so friends of a bot are the other live bot pawns;
// the 2D in the name excludes the vertical axis from the radius test.
void td_ai_friends_within_radius2d(Vm& vm, Frame& f, Object*, uint8_t* result) {
    Object* controller = vm.get_object(f);
    Vec3 center{};
    vm.get_struct(f, &center, sizeof center);
    const float radius = vm.get_float(f);
    vm.finish(f);
    int32_t count = 0;
    auto& w = *vm.world;
    auto* bot_class = vm.linker().find_class("TdGame.TdBotPawn");
    Object* own_pawn = controller ? w.get_object(controller, "Pawn") : nullptr;
    if (bot_class && radius > 0.f) {
        size_t next = 0;
        for (;;) {
            Object* pawn = w.next_actor_of_class(bot_class, &next);
            if (!pawn) break;
            if (pawn == own_pawn || !w.is_live(pawn)) continue;
            int32_t health = 0;
            if (Property* hp = w.prop_of(pawn, "Health"))
                std::memcpy(&health, pawn->props + hp->offset, sizeof health);
            if (health <= 0) continue;
            const Vec3 loc = w.get_vec(pawn, "Location");
            const float dx = loc.x - center.x, dy = loc.y - center.y;
            if (dx * dx + dy * dy <= radius * radius) ++count;
        }
    }
    if (result) std::memcpy(result, &count, sizeof count);
}

// TdAIController.IsWalkingToNode is a pure retail native whose PC body is not
// available. Cooked callers (UpdatePawnFocus) use it to prefer path-node
// focus while the pawn is advancing toward a move target; since full route
// following is not simulated here, the move target the AI scripts assign is
// the closest faithful state, and it correctly reads false for combat
// movement, which never sets one.
void td_ai_is_walking_to_node(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    if (r) put_bool(r, vm.world && vm.world->get_object(self, "MoveTarget") != nullptr);
}

// PC 0x01171a70, the shared ease helper: linear interpolation toward the
// target by clamp(dt*rate, 0, 1) of the remaining difference, snapping to the
// target once the squared difference falls below 1e-4.
float retail_ease(float current, float target, float dt, float rate) {
    if (!(dt != 0.f) || current == target) return current;
    const float diff = target - current;
    if (diff * diff < 0.0001f) return target;
    return current + diff * std::clamp(dt * rate, 0.f, 1.f);
}

// TdBotPawn::InterpolateSlope. The PC body derives the slope angle from the
// Floor normal pitch relative to the pawn facing (positive uphill, negative
// downhill) and eases InterpolatedSlope toward it at a rate of 5/s with the
// shared helper above. Floor is authored as a zero vector until the movement
// code first resolves a contact; retail runs the same math either way.
void td_bot_interpolate_slope(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const float dt = vm.get_float(f);
    vm.finish(f);
    auto& w = *vm.world;
    const Vec3 floorv = w.get_vec(self, "Floor");
    const Rot3 rotation = w.get_rot(self, "Rotation");
    float forward[3];
    rot_to_vector(rotation.pitch, rotation.yaw, forward);
    int32_t floor_rot[3];
    vector_to_rot(&floorv.x, floor_rot);
    const float pitch_deg = float(floor_rot[0]) * (360.f / 65536.f);
    float angle = 90.f - pitch_deg;
    const float dot = floorv.x * forward[0] + floorv.y * forward[1] + floorv.z * forward[2];
    if (dot >= 0.f) angle = -angle;
    const float current = w.get_float(self, "InterpolatedSlope");
    w.set_float(self, "InterpolatedSlope", retail_ease(current, angle, dt, 5.f));
}

// TdMove_BotTurnStanding::CalculateLegTurnAngle. CanDoMove compares
// abs(angle) against the turn-in-place threshold to decide whether the bot
// must rotate toward the focus point. The PC implementation sits in the
// layout-shifted half of the retail binary (cooked property offsets do not
// match the code layout there), so this follows the authored semantics: the
// signed yaw delta from the pawn facing to FocusPoint, in degrees, normalized
// to [-180, 180].
void bot_turn_standing_leg_turn_angle(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    vm.finish(f);
    auto& w = *vm.world;
    float angle = 0.f;
    Object* pawn = w.get_object(self, "PawnOwner");
    if (pawn) {
        const Vec3 focus = w.get_vec(self, "FocusPoint");
        const Vec3 loc = w.get_vec(pawn, "Location");
        const float dx = focus.x - loc.x;
        const float dy = focus.y - loc.y;
        if (dx != 0.f || dy != 0.f) {
            const float target = detmath::atan2(dy, dx) * (180.f / 3.1415926535897932f);
            const float yaw = float(w.get_rot(pawn, "Rotation").yaw) * (360.f / 65536.f);
            angle = std::remainder(target - yaw, 360.f);
        }
    }
    if (result) std::memcpy(result, &angle, sizeof angle);
}

// TdAIController::IsAIBlockingPath. Script movement code asks which pawn, if
// any, obstructs the straight path to pos so the bot can stop or pick another
// lane. The PC implementation is in the layout-shifted region as well; this
// follows the parameter contract: project every other live pawn onto the
// segment, reject those farther than minDistFromLine (falling back to the sum
// of collision radii when the optional argument is zero) and, when
// minTimeToCollision is positive, those the controller's pawn could not reach
// within that time at its current speed.
float pawn_collision_radius(World& w, Object* pawn) {
    Object* cylinder = w.get_object(pawn, "CollisionCylinder");
    if (!cylinder) cylinder = w.get_object(pawn, "Cylinder");
    const float radius = cylinder ? w.get_float(cylinder, "CollisionRadius") : 0.f;
    return radius > 0.f ? radius : 33.f;
}

void td_ai_is_blocking_path(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    Vec3 pos{};
    vm.get_struct(f, &pos, sizeof pos);
    const float min_time = vm.get_float(f);
    const float min_dist = vm.get_float(f);
    vm.finish(f);
    auto& w = *vm.world;
    Object* mine = w.get_object(self, "Pawn");
    Object* hit = nullptr;
    if (mine && w.is_live(mine)) {
        const Vec3 start = w.get_vec(mine, "Location");
        const Vec3 seg{pos.x - start.x, pos.y - start.y, pos.z - start.z};
        const float len2 = seg.x * seg.x + seg.y * seg.y + seg.z * seg.z;
        const Vec3 vel = w.get_vec(mine, "Velocity");
        const float speed = detmath::sqrt(vel.x * vel.x + vel.y * vel.y + vel.z * vel.z);
        const float my_radius = pawn_collision_radius(w, mine);
        auto* pawn_class = vm.linker().find_class("Engine.Pawn");
        size_t next = 0;
        Object* best = nullptr;
        float best_along = 0.f;
        while (pawn_class) {
            Object* pawn = w.next_actor_of_class(pawn_class, &next);
            if (!pawn) break;
            if (pawn == mine || !w.is_live(pawn)) continue;
            const Vec3 loc = w.get_vec(pawn, "Location");
            const Vec3 rel{loc.x - start.x, loc.y - start.y, loc.z - start.z};
            float t = 0.f;
            if (len2 > 0.f)
                t = std::clamp((rel.x * seg.x + rel.y * seg.y + rel.z * seg.z) / len2, 0.f, 1.f);
            const float cx = rel.x - seg.x * t;
            const float cy = rel.y - seg.y * t;
            const float cz = rel.z - seg.z * t;
            const float perp = detmath::sqrt(cx * cx + cy * cy + cz * cz);
            float threshold = min_dist;
            if (!(threshold > 0.f)) threshold = my_radius + pawn_collision_radius(w, pawn);
            if (!(perp < threshold)) continue;
            const float along = t * detmath::sqrt(len2);
            if (min_time > 0.f) {
                if (!(speed > 0.01f) || along / speed > min_time) continue;
            }
            if (!best || along < best_along) {
                best = pawn;
                best_along = along;
            }
        }
        hit = best;
    }
    if (result) std::memcpy(result, &hit, sizeof hit);
}

// TdBotPawn::IsCrouching: the turn/cover state machines ask whether the bot
// is in the crouched pose to pick animations. The PC body is in the
// layout-shifted region; the authored answer is the pawn crouch state bit.
void td_bot_is_crouching(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    vm.finish(f);
    auto& w = *vm.world;
    const uint32_t crouching = w.get_bool(self, "bIsCrouched") ? 1u : 0u;
    if (result) std::memcpy(result, &crouching, sizeof crouching);
}

// TdBotPawn::GetViewpointLocation. Tick caches the standing and crouching
// viewpoints every frame for aiming and cover queries. TdPawn's scripted
// override returns a mesh bone location; the bot native is in the
// layout-shifted region of the PC binary, so this follows the authored
// contract with the cooked heights: BaseEyeHeight above the feet, scaled by
// the crouch/collision height ratio when crouched or forced.
void td_bot_get_viewpoint_location(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    const bool force_crouch = vm.get_bool(f);
    vm.finish(f);
    auto& w = *vm.world;
    Vec3 out = w.get_vec(self, "Location");
    float height = w.get_float(self, "BaseEyeHeight");
    if (!(height > 0.f)) height = 76.f;
    if (force_crouch || w.get_bool(self, "bIsCrouched")) {
        const float crouch = w.get_float(self, "CrouchHeight");
        Object* cylinder = w.get_object(self, "CollisionCylinder");
        const float full = cylinder ? 2.f * w.get_float(cylinder, "CollisionHeight") : 0.f;
        if (crouch > 0.f && full > 0.f)
            height *= crouch / full;
        else
            height *= 0.5f;
    }
    out.z += height;
    if (result) std::memcpy(result, &out, sizeof out);
}

// TdBotPawn::TdSetRotation. The force-walk timer redirects the bot through
// this wrapper instead of the actor rotation setter. The PC body (again in
// the layout-shifted region) returns whether the rotation was applied; the
// runtime applies it to the Rotation property, which is what the movement
// and animation code then reads.
void td_bot_td_set_rotation(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    Rot3 rotation{};
    vm.get_struct(f, &rotation, sizeof rotation);
    vm.finish(f);
    auto& w = *vm.world;
    w.set_rot(self, "Rotation", rotation);
    const uint32_t applied = 1;
    if (result) std::memcpy(result, &applied, sizeof applied);
}

// TdBotPawn::UpdateHitReaction advances the two hit-reaction relay weights
// the aim-offset nodes consume. Scripts never read the relays; the visible
// flinch itself is combat animation, which this runtime documents as a
// boundary. The certain part of the contract is the decay: both relays fall
// back to zero over the blend-out time once the hit impulse ends.
void td_bot_update_hit_reaction(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const float dt = vm.get_float(f);
    vm.finish(f);
    auto& w = *vm.world;
    for (const char* key : {"HitReactionRelay1", "HitReactionRelay2"}) {
        const float relay = w.get_float(self, key);
        if (relay == 0.f) continue;
        float next = relay - dt / 0.6f * (relay > 0.f ? 1.f : -1.f);
        if ((relay > 0.f) != (next > 0.f)) next = 0.f;
        w.set_float(self, key, next);
    }
}

void register_pc_startup(Vm& vm) {
    const struct { const char* path; NativeFn fn; } entries[] = {
        {"Core.Object.QuatFromRotator", from_rotator},
        {"Core.Object.DynamicLoadObject", dynamic_load_object},
        {"Engine.Camera.CheckViewTarget", check_view_target},
        {"Engine.GameInfo.IsPhysXEnhanced", physx_enhanced},
        {"Engine.WorldInfo.GetModifiedPostProcessSettings", modified_post},
        {"TdGame.TdPlayerController.SetNearClippingPlane", set_near_clip},
        {"Engine.PlayerController.SetAudioGroupVolume", set_audio_group_volume},
        {"TdGame.TdPlayerController.SetSoundModeNative", set_sound_mode},
        {"TdGame.TdPlayerController.StopSounds", stop_sounds},
        {"Engine.GameEngine.GetOnlineSubsystem", online_subsystem},
        {"Tp.TpSystemBase.Get", online_subsystem},
        {"Ts.TsSystem.GetTsSystem", get_ts},
        {"Ts.TsSystem.SetTsSystem", set_ts},
        {"TdGame.TdBotPawn.OnContentLoaded", empty_no_parm_native},
        {"TdGame.AITemplate.GetClassFromName", td_template_get_class_from_name},
        {"TdGame.TdAIController.SetBestAnchor", empty_no_parm_native},
        {"TdGame.TdAIController.UpdateAnchor", empty_no_parm_native},
        {"TdGame.TdAIController.SetMoveTarget", td_ai_set_move_target},
        {"TdGame.TdAIController.IsWalkingToNode", td_ai_is_walking_to_node},
        {"TdGame.TdWeapon.LOINotify", td_weapon_loi_notify},
        {"TdGame.TdPawn.CanDropWeapon", td_pawn_can_drop_weapon},
        {"TdGame.TdAIManager.GetNumberOfFriendsWithinRadius2D", td_ai_friends_within_radius2d},
        {"TdGame.TdAIManager.SetLastSeenLocation", td_ai_set_last_seen_location},
        {"TdGame.AITeam.RemoveMember", td_ai_team_remove_member},
        {"TdGame.TdBotPawn.SetAnchor", td_bot_set_anchor},
        {"TdGame.TdBotPawn.InitMoveObjects", td_bot_init_move_objects},
        {"TdGame.TdBotPawn.UpdateWalkingState", td_bot_update_walking_state},
        {"TdGame.TdBotPawn.IsBusyCrouching", td_bot_is_busy_crouching},
        {"TdGame.TdBotPawn.UpdateLeaning", td_bot_update_leaning},
        {"TdGame.TdBotPawn.InterpolateSlope", td_bot_interpolate_slope},
        {"TdGame.TdMove_BotTurnStanding.CalculateLegTurnAngle", bot_turn_standing_leg_turn_angle},
        {"TdGame.TdAIController.IsAIBlockingPath", td_ai_is_blocking_path},
        {"TdGame.TdBotPawn.IsCrouching", td_bot_is_crouching},
        {"TdGame.TdBotPawn.GetViewpointLocation", td_bot_get_viewpoint_location},
        {"TdGame.TdBotPawn.TdSetRotation", td_bot_td_set_rotation},
        {"TdGame.TdAIAnimationController.IsBusyCrouching", td_ai_anim_is_busy_crouching},
        {"TdGame.TdBotPawn.UpdateHitReaction", td_bot_update_hit_reaction},
    };
    for (const auto& entry : entries)
        if (!vm.register_native(entry.path, entry.fn))
            throw std::runtime_error(std::string("missing PC declaration: ") + entry.path);
    // Both classes register the same five PC wrappers (0x00ade710..950).
    using Tilt = MeNativeState::Tilt;
    for (const std::string owner : {"Engine.PlayerController.", "TdGame.TdPlayerController."}) {
        if (!vm.register_native(owner + "SetOnlyUseControllerTiltInput", tilt_option<&Tilt::only>) ||
            !vm.register_native(owner + "SetUseTiltForwardAndBack", tilt_option<&Tilt::forward_back>) ||
            !vm.register_native(owner + "SetControllerTiltDesiredIfAvailable", tilt_option<&Tilt::desired>) ||
            !vm.register_native(owner + "SetControllerTiltActive", activate_tilt) ||
            !vm.register_native(owner + "IsControllerTiltActive", tilt_active))
            throw std::runtime_error("incomplete PC tilt input bindings for " + owner);
    }
}
}  // namespace

Levels parse_levels(std::istream& stream) {
    Levels levels;
    std::set<std::string> seen;
    for (std::string s; stream >> s;) {
        if (s.size() <= 5 || s.compare(0, 5, "Edge_") || s.find_first_not_of(
                "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") != std::string::npos ||
            !seen.insert(NameTable::lower(s)).second)
            throw std::runtime_error("invalid or duplicate Edge level: " + s);
        levels.push_back(s);
    }
    if (stream.bad() || !stream.eof() || levels.empty() || levels.front() != "Edge_p")
        throw std::runtime_error("expected persistent-first Edge manifest");
    return levels;
}

Levels read_levels(const std::string& file) {
    std::ifstream stream(file);
    if (!stream) throw std::runtime_error("cannot read " + file);
    return parse_levels(stream);
}

Levels packages(const Levels& levels) {
    Levels names{"Core", "Engine", "GameFramework", "Ts", "Tp", "TdGame",
                 "TdSharedContent", "TdSpContent"};
    names.insert(names.end(), levels.begin(), levels.end());
    return names;
}

void boot(MeRuntime& rt, const std::string& data, const std::string& plain,
          const Levels& levels, const std::string& language) {
    std::string why;
    auto& lk = rt.linker;
    if (!lk.packages().empty() || levels.empty() || levels.front() != "Edge_p")
        throw std::logic_error("expected fresh Edge runtime");
    rt.data_root = data;
    (void)take_native_export_errors();  // drop any previous runtime's leftovers
    if (!load_pc_config(data + "/game", language, &rt.config, &why)) throw std::runtime_error(why);
    for (const auto& name : packages(levels)) {
        auto p = Package::load_file(plain + "/" + name + ".upk", Package::Mode::kStream, &why);
        if (!p && (name == "TdSharedContent" || name == "TdSpContent"))
            p = Package::load_file(data + "/plain/" + name + ".upk", Package::Mode::kStream, &why);
        if (!p || !p->summary().is_me()) throw std::runtime_error(name + ": expected v536/43 " + why);
        lk.add_package(std::move(p));
    }
    const bool linked = lk.link();
    const auto& s = lk.stats();
    if (!lk.errors().empty()) throw std::runtime_error(lk.errors().front());
    if (!linked || lk.profile() != GameProfile::MirrorsEdge || s.imports_unresolved ||
        s.fields_failed || s.scripts_failed || s.scripts_ok != s.scripts)
        throw std::runtime_error("incomplete Edge link");
    auto& st = rt.instances;
    const bool built = instantiate_all(lk, &st, [&] { rt.applied = apply_config(lk, rt.config, rt.config); });
    if (!st.errors.empty()) throw std::runtime_error(st.errors.front());
    if (!built || st.failures || st.cdos != s.classes || st.tags_failed || st.size_mismatch ||
        st.unknown_props || st.bad_array_index || st.unsupported_props || st.enum_value_missing ||
        rt.applied.import_failed || rt.applied.objects_missing)
        throw std::runtime_error("incomplete Edge instances/config");
    for (const auto& p : lk.packages()) {
        if (!p->io_error().empty()) throw std::runtime_error(p->io_error());
        p->release_bodies();
    }
    rt.vm = std::make_unique<Vm>(lk);
    rt.vm->register_core_natives();
}

namespace {
ScriptArray array(Object* obj, const char* field, PropKind kind) {
    auto* p = obj && obj->cls ? obj->cls->find_prop(names().make(field)) : nullptr;
    if (!p || !obj->props || p->pk != kind || p->elem_size != sizeof(ScriptArray) ||
        (kind == PropKind::Array && prop_element_stride(prop_inner(p)) != sizeof(Object*)))
        throw std::runtime_error(std::string("bad Edge field: ") + field);
    ScriptArray value;
    std::memcpy(&value, obj->props + p->offset, sizeof value);
    return value;
}
}  // namespace

Object* checkpoint(World& world, const std::string& name) {
    if (name.empty()) return nullptr;
    auto* cls = world.linker().find_class("TdGame.TdCheckpoint");
    const auto key = NameTable::lower(name);
    for (auto* actor : world.actors()) {
        if (actor && actor->is_a(cls) &&
            NameTable::lower(str_get(array(actor, "CheckpointName", PropKind::Str))) == key)
            return actor;
    }
    return nullptr;
}

namespace {
void get_client(Vm& vm, Frame& f, Object*, uint8_t* result) {
    vm.finish(f);
    auto* client = static_cast<StoryState&>(state(vm, f)).client;
    if (result) std::memcpy(result, &client, sizeof client);
}

// 00ad35b0: a store tag and optional LocalPlayer. The map store is
// global (DefaultEngine.ini GlobalDataStoreClasses), not player-local.
void find_store(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    const auto tag = vm.get_name(f);
    vm.get_object(f);
    vm.finish(f);
    auto& story = static_cast<StoryState&>(state(vm, f));
    Object* store = self == story.client && tag == vm.world->get_name(story.data, "Tag")
                        ? story.data : nullptr;
    if (result) std::memcpy(result, &store, sizeof store);
}

// 41238: 011a0ea0 -> 012a4a90. Empty FString yields None, otherwise
// return the first world checkpoint matching ActiveCheckpoint (_wcsicmp).
void find_current(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    vm.finish(f);
    auto* found = checkpoint(*vm.world, str_get(array(self, "ActiveCheckpoint", PropKind::Str)));
    if (result) std::memcpy(result, &found, sizeof found);
}

// 00d19f40 -> 00d18f20. ShutDown disables cloth on components that never
// acquired a PhysX cloth object. Enabling it would require a real solver.
void set_cloth(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const bool enable = vm.get_bool(f);
    vm.finish(f);
    if (enable) vm.fail(&f, "cloth simulation requires a PhysX cloth provider");
    vm.world->set_bool(self, "bEnableClothSimulation", false);
}
}  // namespace

Levels restore_levels(World& world, Object* start) {
    auto* wi = world.world_info();
    if (!wi || !start || !wi->package || start->package != wi->package)
        throw std::runtime_error("expected a persistent checkpoint");
    const auto refs = array(start, "StreamingLevels", PropKind::Array);
    std::set<Object*> wanted;
    for (int i = 0; i < refs.num; ++i) {
        auto* level = static_cast<Object**>(refs.data)[i];
        if (!level || !wanted.insert(level).second) throw std::runtime_error("invalid checkpoint level");
    }
    Levels levels{wi->package->name()};
    const auto all = array(wi, "StreamingLevels", PropKind::Array);
    for (int i = 0; i < all.num; ++i) {
        auto* level = static_cast<Object**>(all.data)[i];
        if (wanted.erase(level)) levels.push_back(names().str(world.get_name(level, "PackageName")));
    }
    if (!wanted.empty()) throw std::runtime_error("checkpoint descriptor not in WorldInfo");
    return levels;
}

Session::Session(MeRuntime& runtime)
    : scene(runtime), runtime_(runtime), previous_extent_(retail_extent_enabled()) {}

Session::~Session() {
    if (scene.world.kismet()) scene.world.kismet()->set_action_observer({});
    if (hud_)
        if (auto* audio = audio_instance(*runtime_.vm)) audio->set_voice_observer({});
    player_.reset();
    streaming.reset();
    set_retail_extent(previous_extent_);
    if (runtime_.vm->me_state == &state_) runtime_.vm->me_state = nullptr;
}

void Session::load_collision(const std::string& level, const std::string& directory) {
    auto& lk = runtime_.linker;
    LevelCollisionIdentity id;
    std::string why;
    if (!level_collision_identity(lk, level, "", &id, &why, &hashes_, 3))
        throw std::runtime_error(level + ": " + why);
    auto load = [&](LevelCollisionWorld& target, const char* suffix) {
        auto image = std::make_unique<CollisionGeometry>();
        const auto file = directory + "/" + level + suffix;
        if (!image->load_level_cooked(file, lk, id.key, id.sources, &why, 3) ||
            !target.adopt(level, std::move(image))) throw std::runtime_error(file + ": " + why);
    };
    load(scene.collision, ".alc");
    if (level == "Edge_Pt1" || level == "Edge_Pt1-Pt2_Slc" || level == "Edge_Pt2") {
        me_volume_key(id.key);
        load(scene.volumes, ".volumes.alc");
    }
}

namespace {

// Bot animation sets are assigned to the spawned meshes by script at runtime
// (no cooked object references them statically), so neither the dependency
// walk nor the cooked per-level manifests can select them. They all follow
// the AS_AI* naming convention in the startup packages; retain every sequence
// of those sets while the package bodies are still available.
void collect_factory_ai_sequences(Linker& lk, std::vector<Object*>& out) {
    Class* anim_set = lk.find_class("Engine.AnimSet");
    if (!anim_set) return;
    for (auto* object : lk.objects()) {
        if (!object || object->export_index < 0 || !object->props || !object->cls ||
            !object->is_a(anim_set))
            continue;
        if (names().str(object->name).find("AS_AI") != 0) continue;
        const auto* prop = object->cls->find_prop(names().make("Sequences"));
        if (!prop) continue;
        const auto* arr = reinterpret_cast<const ScriptArray*>(object->props + prop->offset);
        if (!arr || !arr->data) continue;
        for (int32_t i = 0; i < arr->num; ++i) {
            Object* seq = nullptr;
            std::memcpy(&seq, static_cast<const uint8_t*>(arr->data) + size_t(i) * sizeof seq,
                        sizeof seq);
            if (seq) out.push_back(seq);
        }
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
}

}  // namespace

void Session::prepare(const Levels& levels, const std::string& root) {
    auto& w = scene.world;
    auto& vm = *runtime_.vm;
    auto& lk = runtime_.linker;
    if (collision_world() || streaming_instance()) throw std::logic_error("active world");
    root_ = root;
    set_retail_extent(true);  // one-based SeqAct_Switch indices, not legacy replay slots
    std::string why;
    instance_me_meshes(w);
    if (!w.adopt_levels(levels, &why)) throw std::runtime_error(why);
    if (restore_levels(w, checkpoint(w, "Edge_Start")) != levels)
        throw std::runtime_error("manifest disagrees with Edge_Start");
    for (const auto& level : levels) load_collision(level, root + "/zone0");
    w.capture_volume_model_bounds(w.actors());
#ifdef __vita__
    w.configure_touch_broadphase(TouchBroadphaseMode::On);
#else
    w.configure_touch_broadphase(TouchBroadphaseMode::Check);
#endif
    animtree_preload(lk);
    // Kismet factories spawn bot pawns and the helicopter long after the
    // startup packages are released: their class defaults are Pawn instances,
    // so the level-asset dependency walk reaches every mesh, animation set
    // and tree-referenced sequence they can ever play. Retain those bodies
    // now; a later spawn cannot reread TdGame/TdSpContent after release.
    {
        Class* bot = lk.find_class("TdGame.TdBotPawn");
        Class* vehicle = lk.find_class("TdGame.TdVehicle");
        std::vector<Object*> factory_defaults;
        for (auto* o : lk.objects())
            if (o && o->kind == ObjKind::Class) {
                auto* cls = static_cast<Class*>(o);
                if ((bot && class_is_a(cls, bot)) || (vehicle && class_is_a(cls, vehicle)))
                    if (cls->cdo) factory_defaults.push_back(cls->cdo);
            }
        if (!factory_defaults.empty()) {
            animtree_retain_level_assets(lk, factory_defaults, {}, "TdFactories");
            // The dependency walk only keeps clips whose names appear in
            // animation trees. Bots also play clips their scripts look up by
            // name at runtime (hit reactions, move anims), and their sets are
            // assigned by script, so no static scan can enumerate them.
            std::vector<Object*> sequences;
            collect_factory_ai_sequences(lk, sequences);
            if (!sequences.empty())
                animtree_retain_native_assets(lk, sequences, "TdFactoryMoves", true);
        }
    }
    input_ = MeParkourInput(lk);
    // Keep the root tracks before releasing package bytes, but not the
    // zipline and beam pointers that the first input tick caches from Pt1.
    pt2_input_ = std::make_unique<MeParkourInput>(input_);
    const auto failures = take_native_export_errors();
    if (!failures.empty()) throw std::runtime_error(failures.front());
    actor_collision_reset();
    actor_collision_bind(lk);
    set_collision_world(&scene.collision);
    w.register_natives();
    register_engine_actor_natives(vm, w);
    register_anim_natives(vm, w);
    register_kismet_natives(vm, w);
    register_pc_startup(vm);
    register_me_player_natives(vm);
    register_me_parkour_natives(w, vm);
    vm.me_state = &state_;
    streaming = register_streaming(vm, w, [root, data_root = runtime_.data_root](const std::string& name, std::string* error) {
        auto pkg = Package::load_file(root + "/plain/" + name + ".upk", Package::Mode::kStream, error);
        if (!pkg && !data_root.empty())
            pkg = Package::load_file(data_root + "/plain/" + name + ".upk", Package::Mode::kStream, error);
        return pkg;
    }, false);
    streaming->set_stock_kismet_actions(true);
    register_audio_natives(vm, w);
    if (!vm.register_native("Engine.UIInteraction.GetDataStoreClient", get_client) ||
        !vm.register_native("Engine.DataStoreClient.FindDataStore", find_store) ||
        !vm.register_native("TdGame.TdCheckpointManager.FindCurrentCheckpoint", find_current) ||
        !vm.register_native("Engine.SkeletalMeshComponent.SetEnableClothSimulation", set_cloth))
        throw std::runtime_error("missing SP01 native declaration");
    if (!streaming->initialize(levels, &why)) throw std::runtime_error(why);
    for (const auto& pkg : lk.packages()) pkg->release_bytes();
    streaming->set_event_sink([this](const StreamingEvent& change) { stream_changed(change); });
    w.kismet()->set_action_observer([this](Object* op, int pin) {
        if (op->package == scene.world.world_info()->package) {
            if (op->cls->name == names().make("SeqAct_MultiLevelStreaming") ||
                op->cls->name == names().make("SeqAct_DisableLoadFromLastCheckpoint") ||
                op->cls->name == names().make("SeqAct_TdCheckpoint"))
                actions.emplace_back(op->export_index + 1, pin);
            if (op->cls->name == names().make("SeqAct_TdCheckpoint")) {
                auto targets = scene.world.kismet()->linked_object_values(op, "Checkpoint");
                if (targets.size() != 1 || !targets.front()) throw std::runtime_error("invalid checkpoint link");
                select_checkpoint(targets.front());
            }
        }
        tutorial_action(op, pin);
        if (action_observer_) action_observer_(op, pin);
    });
}

void Session::stream_changed(const StreamingEvent& change) {
    changes.push_back(change);
    const auto& name = change.package;
    if (!change.loaded) {
        scene.collision.drop(name);
        scene.volumes.drop(name);
        return;
    }
    if (scene.collision.level(name)) return;  // visibility change
    auto& w = scene.world;
    instance_me_meshes(w);
    load_collision(name, root_ + "/zone2");
    w.capture_volume_model_bounds(w.actors());
    for (const auto& pkg : w.linker().packages())
        if (pkg && pkg->name() == name) pkg->release_bytes();
}

MeHudLiveTelemetry Session::hud_telemetry() {
    MeHudLiveTelemetry out = scene.hud_telemetry();
    out.active_checkpoint = active_checkpoint();
    return out;
}

std::string Session::active_checkpoint() const {
    return str_get(array(state_.manager, "ActiveCheckpoint", PropKind::Str));
}

void Session::select_checkpoint(Object* start) {
    auto& w = scene.world;
    if (!start || !start->is_a(w.linker().find_class("TdGame.TdCheckpoint")) ||
        start->package != w.world_info()->package) throw std::runtime_error("invalid story checkpoint");
    auto set = [&](const char* name, const std::string& value) {
        auto* p = w.prop_of(state_.manager, name);
        if (!p || p->pk != PropKind::Str) throw std::runtime_error(name);
        str_set(*reinterpret_cast<ScriptArray*>(state_.manager->props + p->offset), value);
    };
    set("ActiveMap", start->package->name());
    set("ActiveCheckpoint", str_get(array(start, "CheckpointName", PropKind::Str)));
    auto* weight = w.prop_of(start, "CheckpointWeight");
    auto* active = w.prop_of(state_.manager, "ActiveCheckpointWeight");
    if (!weight || !active || weight->pk != PropKind::Int || active->pk != PropKind::Int)
        throw std::runtime_error("invalid checkpoint weight fields");
    std::memcpy(state_.manager->props + active->offset, start->props + weight->offset, sizeof(int32_t));
    if (checkpoint_observer_) checkpoint_observer_(active_checkpoint());
}

namespace {
uint32_t hud_milliseconds(double seconds) {
    if (!(seconds > 0) || seconds > UINT32_MAX / 1000.) return 0;
    return uint32_t(std::max(1., std::round(seconds * 1000.)));
}
}  // namespace

void Session::tutorial_action(Object* op, int input) {
    if (!hud_ || !op || op->cls != tutorial_messages_ || !op->props) return;
    auto* p = scene.world.prop_of(op, "TutorialMessage");
    if (!p || p->pk != PropKind::Str) return;
    const auto key = str_get(*reinterpret_cast<const ScriptArray*>(op->props + p->offset));
    if (input != 0 || key.empty()) hud_->clear_prompt();
    else if (hud_->state().prompt.empty() || scene.world.get_bool(op, "bReplaceCurrentMessage"))
        hud_->prompt(key, hud_milliseconds(scene.world.get_float(op, "Duration")));
}

MeHud& Session::enable_hud(MeHudLanguage language) {
    auto* audio = audio_instance(*runtime_.vm);
    auto* messages = runtime_.linker.find_class("TdGame.SeqAct_TdTutorialMessage");
    if (!audio || !messages || !scene.world.kismet() || hud_ || player_)
        throw std::logic_error("HUD requires a prepared Edge story before login");
    hud_ = std::make_unique<MeHud>(runtime_.config, language);
    tutorial_messages_ = messages;
    auto* client = runtime_.linker.find_class("TdGame.TdGameUISceneClient");
    auto* message = runtime_.linker.find_class("TdGame.TdUIScene_TutorialHUDMessage");
    if (!client || !message) throw std::runtime_error("missing tutorial HUD classes");
    state_.scene_client = runtime_.vm->new_object(client, scene.world.game_engine(), names().make("SceneClient"));
    state_.tutorial_message = runtime_.vm->new_object(message, state_.scene_client, names().make("TutorialMessage"));
    scene.world.set_object(state_.tutorial_message, "SceneClient", state_.scene_client);
    state_.hud = hud_.get();
    hud_->enter_game();
    hud_->set_resume_only(true);
    audio->set_voice_observer([this](const AudioMixer::Event& e) {
        using Kind = AudioMixer::Event::Kind;
        if (e.kind == Kind::Start) {
            // SP01 voices live in several A_VO banks rather than the single
            // SP00 package prefix. MeHud::voice rejects rows without captions.
            if (e.wave.compare(0, 4, "A_VO") != 0) return;
            if (hud_->voice(e.wave.substr(e.wave.find_last_of('.') + 1), hud_milliseconds(e.duration))) {
                caption_instance_ = e.instance;
                caption_leaf_ = e.leaf;
            }
        } else if (e.instance == caption_instance_ && (e.leaf < 0 || e.leaf == caption_leaf_)) {
            hud_->stop_subtitles();
            caption_instance_ = 0;
        }
    });
    return *hud_;
}

MeHudAction Session::press_hud(MeHudKey key) {
    if (!hud_ || !player_) throw std::logic_error("no active Edge HUD");
    return hud_->press(key);
}

GameStartup Session::start() {
    if (!streaming || player_) throw std::logic_error("expected a prepared Edge world");
    auto& w = scene.world;
    auto make = [&](const char* type, Object* owner) {
        auto* cls = w.linker().find_class(type);
        if (!cls) throw std::runtime_error(type);
        auto* object = runtime_.vm->new_object(cls, owner, cls->name);
        if (!object) throw std::runtime_error(type);
        return object;
    };
    state_.client = make("Engine.DataStoreClient", w.game_engine());
    state_.data = make("TdGame.UIDataStore_TdGameData", state_.client);
    state_.manager = make("TdGame.TdCheckpointManager", state_.data);
    w.set_object(state_.data, "CheckpointManager", state_.manager);
    w.set_object(state_.manager, "GameData", state_.data);
    auto* start = checkpoint(w, "Edge_Start");
    select_checkpoint(start);
    player_ = std::make_unique<LocalPlayer>(scene.world, *runtime_.vm);
    auto game = start_game(w, *runtime_.vm, "?Name=Player?LoadCheckpoint=" + active_checkpoint(), player_.get());
    if (game.player_start == start && game.pawn) {
        for (auto* ev : w.kismet()->events())
            if (ev->cls->name == names().make("SeqEvt_TdCheckpointLoaded") &&
                w.get_object(ev, "Originator") == start)
                w.kismet()->activate_event(ev, start, game.pawn);
    }
    return game;
}

bool Session::tick(const PadSample& pad) {
    if (!player_ || scene.world.local_player() != player_.get()) throw std::logic_error("no active player");
    if (pt2_input_ && !scene.collision.level("Edge_Pt1")) {
        input_ = std::move(*pt2_input_);
        pt2_input_.reset();
        // Preserve button edges across the handoff without replaying presses.
        input_.update(held_, [](const char*) {});
    }
    const bool active = input_.tick(scene, pad);
    held_ = active ? pad.buttons : pad.buttons & MeStart;
    return active;
}

bool Session::player_view(PlayerCameraPOV& view, std::string& error) const {
    auto& w = scene.world;
    if (!w.event_errors().empty()) error = w.event_errors().begin()->first;
    else if (!w.vm().missing_natives().empty()) error = "missing " + *w.vm().missing_natives().begin();
    else if (auto failures = take_native_export_errors(); !failures.empty()) error = failures.front();
    else if (!player_ || w.local_player() != player_.get() || !player_->camera_pov(&view) ||
             !std::isfinite(near_clip()) || near_clip() <= 0) error = "invalid story camera";
    else return true;
    return false;
}
}  // namespace amr::sp01
