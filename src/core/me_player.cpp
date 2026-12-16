// GOG 41238 player natives. The reflected host layouts are not the PC offsets.
#include "me_world.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>

#include "animtree.h"
#include "linker.h"
#include "movement.h"
#include "props.h"
#include "ue_math.h"

namespace amr {
namespace {
Property* field(Struct* type, const char* name, PropKind kind) {
    auto* p = type ? type->find_prop(names().make(name)) : nullptr;
    if (!p || p->pk != kind)
        throw VmError{std::string("unexpected PC field: ") + name};
    return p;
}

struct Array {
    ScriptArray& values;
    Property* inner;
    int stride;

    Array(Object* owner, const char* name, PropKind kind)
        : Array(owner, field(owner->cls, name, PropKind::Array)) {
        if (!inner || inner->pk != kind || stride <= 0 || values.num < 0 ||
            (values.num && !values.data)) throw VmError{std::string("invalid array: ") + name};
    }
    uint8_t* at(int i) const {
        return static_cast<uint8_t*>(values.data) + size_t(i) * stride;
    }
    void resize(int n) {
        array_resize(values, n, stride);
        if (values.num != n) throw VmError{"player array allocation failed"};
    }
private:
    Array(Object* owner, Property* p)
        : values(*reinterpret_cast<ScriptArray*>(owner->props + p->offset)),
          inner(prop_inner(p)), stride(inner ? prop_element_stride(inner) : 0) {}
};

void init_moves(Vm& vm, Frame& f, Object* pawn, uint8_t*) {
    vm.finish(f);
    auto& world = *vm.world;
    Array classes(pawn, "MoveClasses", PropKind::Class);
    Array moves(pawn, "Moves", PropKind::Object);
    auto* base = vm.linker().find_class("TdGame.TdMove");
    if (!base || classes.stride != sizeof(Object*) || moves.stride != sizeof(Object*))
        vm.fail(&f, "incompatible TdPawn movement arrays");
    auto** types = static_cast<Object**>(classes.values.data);
    moves.resize(classes.values.num);
    auto** slots = static_cast<Object**>(moves.values.data);
    const bool bot = pawn->is_a(vm.linker().find_class("TdGame.TdBotPawn"));
    // 0x012bdfd0: the two wall-run directions use the same mutable move as
    // the generic wall-run. Slot 4 constructs it using MoveClasses[40].
    constexpr int right = 4, left = 5, shared = 40;
    for (int i = 0; i < classes.values.num; ++i) {
        if (!types[i]) {
            slots[i] = nullptr;
            continue;
        }
        if (i == left || i == shared) {
            slots[i] = slots[right];
            continue;
        }
        const int source = i == right ? shared : i;
        Object* type = source < classes.values.num ? types[source] : nullptr;
        if (!type || type->kind != ObjKind::Class || !class_is_a(static_cast<Class*>(type), base))
            vm.fail(&f, "invalid MoveClasses entry " + std::to_string(source));
        auto* move = world.new_subobject(static_cast<Class*>(type), pawn, nullptr,
            names().make(names().str(type->name) + "_" + std::to_string(i)));
        world.set_object(move, "PawnOwner", pawn);
        if (bot) world.set_object(move, "BotOwner", pawn);
        slots[i] = move;
    }
}

void get_move(Vm& vm, Frame& f, Object* pawn, uint8_t* result) {
    vm.finish(f);
    if (result) *result = vm.world->get_byte(pawn, "MovementState");
}

void is_in_move(Vm& vm, Frame& f, Object* pawn, uint8_t* result) {
    const auto move = vm.get_byte(f);
    vm.finish(f);
    const uint32_t match = move == vm.world->get_byte(pawn, "MovementState");
    if (result) std::memcpy(result, &match, sizeof match);
}

void sync_legs(Vm& vm, Frame& f, Object* pawn, uint8_t*) {
    vm.finish(f);
    auto* first = vm.world->get_object(pawn, "MasterSync1p");
    auto* third = vm.world->get_object(pawn, "MasterSync3p");
    if (!first || !third || first == third || first->package || third->package)
        vm.fail(&f, "missing private MasterSync nodes");
    Array src(first, "Groups", PropKind::Struct), dst(third, "Groups", PropKind::Struct);
    auto* group = prop_struct_type(dst.inner);
    if (!group || prop_struct_type(src.inner) != group || src.values.num < dst.values.num)
        vm.fail(&f, "incompatible MasterSync groups");
    // 0x012b9f80 copies the two shared values, not the node arrays or rates.
    auto* shared = field(group, "bUseSharedMasterControlNode", PropKind::Bool);
    auto* pos = field(group, "SharedMasterRelativePosition", PropKind::Float);
    auto* delta = field(group, "SharedMasterMoveDelta", PropKind::Float);
    for (int i = 0; i < dst.values.num; ++i) {
        if (!bool_get(shared, dst.at(i) + shared->offset)) continue;
        for (auto* p : {pos, delta})
            std::memcpy(dst.at(i) + p->offset, src.at(i) + p->offset, sizeof(float));
    }
}

template<bool with_shadow>
void set_owner_no_see(Vm& vm, Frame& f, Object* component, uint8_t*) {
    const bool hide = vm.get_bool(f);
    vm.finish(f);
    vm.world->set_bool(component, with_shadow ? "bOwnerNoSeeWithShadow" : "bOwnerNoSee", hide);
}

void play_in_editor(Vm& vm, Frame& f, Object*, uint8_t* result) {
    vm.finish(f);
    // Both the host and Vita run cooked game packages, not a PIE session.
    const uint32_t editor = 0;
    if (result) std::memcpy(result, &editor, sizeof editor);
}

float length_squared(Vec3 v) {
    return v.x*v.x + v.y*v.y + v.z*v.z;
}

void set_root_offset(Vm& vm, Frame& f, Object* pawn, uint8_t*) {
    Vec3 offset;
    vm.get_struct(f, &offset, sizeof offset);
    float blend = std::max(0.f, vm.get_float(f));
    uint8_t space = vm.get_byte(f);
    if (!vm.last_parm_given()) space = 1;
    vm.finish(f);
    auto& w = *vm.world;
    // PC 0x012b2430: a zero offset fades the existing translation out.
    const float target = length_squared(offset) > .1f*.1f ? 1.f : 0.f;
    for (const char* name : {"RootControl1p", "RootControl3p"}) {
        auto* control = w.get_object(pawn, name);
        if (!control) continue;
        if (control->package) vm.fail(&f, "root offset would modify a template");
        if (target) {
            w.set_vec(control, "BoneTranslation", offset);
            w.set_byte(control, "BoneTranslationSpace", space);
        }
        if (target != w.get_float(control, "StrengthTarget") || blend < w.get_float(control, "BlendTimeToGo")) {
            w.set_float(control, "StrengthTarget", target);
            w.set_float(control, "BlendTimeToGo", blend);
            if (!blend) w.set_float(control, "ControlStrength", target);
        }
    }
}

int read_int(Object* o, const char* name) {
    int value;
    std::memcpy(&value, o->props + field(o->cls, name, PropKind::Int)->offset, sizeof value);
    return value;
}

void set_aim_profile(Vm& vm, Frame& f, Object* node, uint8_t*) {
    const Name requested = vm.get_name(f);
    vm.finish(f);
    auto& w = *vm.world;
    // 0x00cef790 searches the template when present, but writes the index
    // and invalidates the bone mapping only on the live node (0x00cf6330).
    auto* model = w.get_object(node, "TemplateNode");
    Array profiles(model ? model : node, "Profiles", PropKind::Struct);
    auto* name = field(prop_struct_type(profiles.inner), "ProfileName", PropKind::Name);
    for (int i = 0; i < profiles.values.num; ++i) {
        Name candidate;
        std::memcpy(&candidate, profiles.at(i) + name->offset, sizeof candidate);
        if (candidate != requested) continue;
        if (i == read_int(node, "CurrentProfileIndex")) return;
        if (node->package) vm.fail(&f, "aim profile would modify a template");
        auto* index = field(node->cls, "CurrentProfileIndex", PropKind::Int);
        std::memcpy(node->props + index->offset, &i, sizeof i);
        Array(node, "RequiredBones", PropKind::Byte).resize(0);
        Array(node, "BoneToAimCpnt", PropKind::Int).resize(0);
        // Graph-only startup has no decoded reference skeleton. Never
        // present a stale mapping as the bone indices of the new profile.
        return;
    }
}

void set_difficulty(Vm& vm, Frame& f, Object* pawn, uint8_t*) {
    const int level = vm.get_int(f);
    vm.finish(f);
    if (level < 0 || level > 2) return;
    // 0x012b25c0 selects the same column in the six per-pawn settings.
    const char* columns[] = {"Easy", "Medium", "Hard"};
    for (const char* key : {"ArmorBulletsHead", "ArmorBulletsBody", "ArmorBulletsLegs",
                            "ArmorMeleeHead", "ArmorMeleeBody", "ArmorMeleeLegs"}) {
        const auto settings = std::string(key) + "Settings";
        auto* table = field(pawn->cls, settings.c_str(), PropKind::Struct);
        auto* src = field(prop_struct_type(table), columns[level], PropKind::Float);
        auto* dest = field(pawn->cls, key, PropKind::Float);
        std::memcpy(pawn->props + dest->offset, pawn->props + table->offset + src->offset, sizeof(float));
    }
}

void mobility(Vm& vm, Frame& f, Object* pawn, uint8_t* result) {
    vm.finish(f);
    const float level = vm.world->get_float(pawn, "TaserDamageLevel");
    const float value = std::clamp(1.f - level * .01f, 0.f, 1.f);
    if (result) std::memcpy(result, &value, sizeof value);
}

void regenerate_health(Vm& vm, Frame& f, Object* pawn, uint8_t*) {
    const float dt = vm.get_float(f);
    vm.finish(f);
    auto& w = *vm.world;
    const float elapsed = w.get_float(pawn, "TimeSinceLastDamage") + dt;
    const float recovery = w.get_float(pawn, "TimeSinceLastTaserDamage") + dt;
    w.set_float(pawn, "TimeSinceLastDamage", elapsed);
    w.set_float(pawn, "TimeSinceLastTaserDamage", recovery);
    const auto health = read_int(pawn, "Health");
    const auto maximum = read_int(pawn, "MaxHealth");
    if (elapsed >= w.get_float(pawn, "RegenerateDelay") && health >= 0 && health < maximum) {
        float fraction = w.get_float(pawn, "HealthFrac") + dt*w.get_float(pawn, "RegenerateHealthPerSecond");
        // 0x012b195f sets MXCSR to 0x3f80 (round down) for this conversion.
        const int points = ue_trunc(std::floor(fraction));
        if (points > 0) {
            fraction -= float(points);
            const int updated = health + std::min(points, maximum - health);
            std::memcpy(pawn->props + field(pawn->cls, "Health", PropKind::Int)->offset, &updated, sizeof updated);
        }
        w.set_float(pawn, "HealthFrac", fraction);
    }
    auto decay = [&](const char* amount, const char* rate) {
        const auto previous = w.get_float(pawn, amount);
        if (previous > 0.f) w.set_float(pawn, amount, std::max(0.f, previous - dt*w.get_float(pawn, rate)));
    };
    decay("StunDamageLevel", "RegenerateFromStunPerSecond");
    if (recovery >= w.get_float(pawn, "TaserRegenerateDelay"))
        decay("TaserDamageLevel", "RegenerateFromTaserPerSecond");
}

void velocity_variables(Vm& vm, Frame& f, Object* pawn, uint8_t*) {
    vm.finish(f);
    auto& w = *vm.world;
    auto velocity = w.get_vec(pawn, "Velocity");
    auto update = [&](const char* magnitude, const char* direction) {
        const float speed = detmath::sqrt(length_squared(velocity));
        if (speed <= 1.e-8f) {
            w.set_float(pawn, magnitude, 0.f);
            w.set_vec(pawn, direction, {});
        } else {
            const float scale = 1.f / speed;
            w.set_float(pawn, magnitude, speed);
            w.set_vec(pawn, direction, {velocity.x * scale, velocity.y * scale, velocity.z * scale});
        }
    };
    update("VelocityMagnitude", "VelocityDir");
    velocity.z = 0.f;
    update("VelocityMagnitude2D", "VelocityDir2D");
}

void walk_acceleration(Vm& vm, Frame& f, Object* pawn, uint8_t* result) {
    const float forward = vm.get_float(f);
    const float strafe = vm.get_float(f);
    vm.get_int(f);  // DeltaRotation is consumed, but not used by 0x012b57f0.
    const float dt = vm.get_float(f);
    vm.finish(f);
    auto& w = *vm.world;
    const auto rot = w.get_rot(pawn, "Rotation");
    float x[3], y[3], z[3];
    rot_axes(rot.pitch, rot.yaw, rot.roll, x, y, z);
    Vec3 direction{forward*x[0] + strafe*y[0], forward*x[1] + strafe*y[1], forward*x[2] + strafe*y[2]};
    const float size2 = length_squared(direction);
    Vec3 acc{};
    if (size2 < 1.e-8f) {
        w.set_float(pawn, "SpeedSprintEnergy", 0.f);
    } else {
        const float scale = 1.f / detmath::sqrt(size2);
        direction = {direction.x*scale, direction.y*scale, direction.z*scale};
        auto dot = [](const float* axis, Vec3 v) { return axis[0]*v.x + axis[1]*v.y + axis[2]*v.z; };
        const float along = dot(x, direction);
        const float base = w.get_float(pawn, "SpeedMaxBaseVelocity");
        const float minimum = w.get_float(pawn, "SpeedMinBaseVelocity");
        float energy = w.get_float(pawn, "SpeedSprintEnergy");
        if (energy > 0.f) {
            const auto decay = w.get_float(pawn, "SpeedEnergyDecelerationTime");
            if (!(decay > 0.f)) vm.fail(&f, "invalid sprint deceleration time");
            const float alignment = std::clamp(along, 0.f, .9f);
            const float loss = 1.f - detmath::pow(alignment, w.get_float(pawn, "SpeedEnergyDecelerationExponent"));
            energy = std::max(0.f, energy - (w.get_float(pawn, "GroundSpeed") - base) * loss / decay * dt);
            w.set_float(pawn, "SpeedSprintEnergy", energy);
        }
        // Keep the minimum speed in the normalized direction; scale only
        // the remaining speed by stick deflection. Ground drag is absent in air.
        const float extra = base - minimum + energy;
        const Vec3 v = w.get_vec(pawn, "Velocity");
        const float ax = (along*minimum + forward*extra - dot(x, v)) *
                         w.get_float(pawn, "SpeedWalkVelocityAccelerationFactor");
        const float ay = (dot(y, direction)*minimum + strafe*extra - dot(y, v)) *
                         w.get_float(pawn, "SpeedStrafeVelocityAccelerationFactor");
        float drag = 0.f;
        if (w.get_byte(pawn, "Physics") != PHYS_Falling) {
            auto* volume = w.get_object(pawn, "PhysicsVolume");
            if (!volume) volume = w.get_object(w.world_info(), "DefaultPhysicsVolume");
            drag = .1f * (volume ? w.get_float(volume, "GroundFriction") : kDefaultGroundFriction);
        }
        auto axis = [&](int i, float speed) {
            return .1f * std::floor((ax*x[i] + ay*y[i] + drag*speed) * 10.f + .5f);
        };
        acc = {axis(0, v.x), axis(1, v.y), axis(2, v.z)};
    }
    if (result) std::memcpy(result, &acc, sizeof acc);
}

void update_arms(Vm& vm, Frame& f, Object* pawn, uint8_t*) {
    vm.get_float(f);
    vm.finish(f);
    // 0x012b48c0 operates only when the active Mesh has a constant
    // material instance at index zero. Do not mutate a shared asset.
    auto* p = field(pawn->cls, "Mesh", PropKind::Component);
    Object* mesh;
    std::memcpy(&mesh, pawn->props + p->offset, sizeof mesh);
    if (!mesh) return;
    Array materials(mesh, "Materials", PropKind::Object);
    if (!materials.values.num) return;
    Object* material;
    std::memcpy(&material, materials.at(0), sizeof material);
    if (!material || !material->is_a(vm.linker().find_class("Engine.MaterialInstanceConstant"))) return;
    vm.fail(&f, "first-person material requires a decoded arm pose");
}

void update_player_navigation(Vm& vm, Frame& f, Object* manager, uint8_t*) {
    vm.finish(f);
    auto& w = *vm.world;
    if (read_int(manager, "ShieldFormations") > 0)
        vm.fail(&f, "team navigation requires formation updates");
    auto* current = w.get_object(manager, "PlayerNavigationPoint");
    auto* cursor = w.get_object(manager, "CurrentNavPointToCheck");
    auto* head = w.get_object(w.world_info(), "NavigationPointList");
    const auto last = w.get_vec(manager, "LastSeenLocation");
    auto distance = [&](Object* node) {
        auto p = w.get_vec(node, "Location");
        return length_squared({p.x-last.x, p.y-last.y, p.z-last.z});
    };
    float best = current ? distance(current) : std::numeric_limits<float>::max();
    auto* closest = current;
    // The PC manager advances a rolling search, not a full sort (0x01246c30).
    for (int i = 0; i < 50; ++i) {
        if (!cursor) {
            cursor = head;
            if (!cursor) break;
            continue;
        }
        if (w.get_bool(cursor, "bCanBePlayerNavigationPoint")) {
            const float d = distance(cursor);
            if (d < best) { closest = cursor; best = d; }
        }
        cursor = w.get_object(cursor, "nextNavigationPoint");
    }
    w.set_object(manager, "CurrentNavPointToCheck", cursor);
    if (closest != current) {
        w.set_object(manager, "PlayerNavigationPoint", closest);
        const int zero = 0;
        std::memcpy(manager->props + field(manager->cls, "NumNotifiedAI", PropKind::Int)->offset,
                    &zero, sizeof zero);
    }
}

void flush_timeline(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    // 0x012c9d80 clears diagnostic history, not sequence playback positions.
    animtree_runtime(*vm.world, self)->reset_trace_clock();
}

void flush_weights(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    animtree_runtime(*vm.world, self)->clear_trace_weights();
}

void all_anim_nodes(Vm& vm, Frame& f, Object* component, uint8_t*) {
    Object* filter = vm.get_object(f);
    uint8_t scratch[sizeof(Object*)]{};
    auto* out = vm.get_ref(f, scratch);
    vm.finish(f);
    auto* node = vm.linker().find_class("Engine.AnimNode");
    auto* base = filter && filter->kind == ObjKind::Class ? static_cast<Class*>(filter) : node;
    if (!base || !class_is_a(base, node)) vm.fail(&f, "expected AnimNode class");
    // CacheAnimNodes runs before the first pose. The iterator must not
    // include SkelControls even when the caller passes no class filter.
    auto* tree = animtree_runtime(*vm.world, component);
    const bool ready = tree && tree->graph_ready();
    size_t next = 0;
    vm.iterate(f, [&] {
        while (ready && next < tree->nodes().size()) {
            auto* n = tree->nodes()[next++];
            if (!n->is_a(base)) continue;
            std::memcpy(out, &n, sizeof n);
            return true;
        }
        return false;
    });
}

uint8_t equipment_type(World& w, Object* pawn) {
    auto* item = w.get_object(pawn, "MyWeapon");
    return item ? w.get_byte(item, "WeaponType") : 0;
}

void get_equipment_type(Vm& vm, Frame& f, Object* pawn, uint8_t* result) {
    vm.finish(f);
    if (result) *result = equipment_type(*vm.world, pawn);
}

void walking_state(Vm& vm, Frame& f, Object* pawn, uint8_t*) {
    vm.finish(f);
    auto& w = *vm.world;
    auto state = w.get_byte(pawn, "OverrideWalkingState");
    if (state == 6) {  // WAS_None: use horizontal speed and the pawn's thresholds.
        const auto v = w.get_vec(pawn, "Velocity");
        const auto speed = detmath::sqrt(v.x*v.x + v.y*v.y);
        state = 0;
        for (auto* threshold : {"SneakVelocity", "WalkVelocity", "JogVelocity", "RunVelocity", "SprintVelocity"}) {
            if (speed < w.get_float(pawn, threshold)) break;
            ++state;
        }
        if (equipment_type(w, pawn) == 1) {
            if (state == 1) state = 2;
            if (state == 5) state = 4;
        }
    }
    w.set_byte(pawn, "CurrentWalkingState", state);
}

void set_material_scalar(Object* instance, Name key, float value) {
    Array scalars(instance, "ScalarParameterValues", PropKind::Struct);
    auto* type = prop_struct_type(scalars.inner);
    auto* name = field(type, "ParameterName", PropKind::Name);
    auto* amount = field(type, "ParameterValue", PropKind::Float);
    int i = 0;
    for (; i < scalars.values.num; ++i) {
        Name current;
        std::memcpy(&current, scalars.at(i) + name->offset, sizeof current);
        if (current == key) break;
    }
    if (i == scalars.values.num) {
        scalars.resize(i + 1);
        std::memcpy(scalars.at(i) + name->offset, &key, sizeof key);
    }
    std::memcpy(scalars.at(i) + amount->offset, &value, sizeof value);
}

void hud_post_process(Vm& vm, Frame& f, Object* hud, uint8_t*) {
    const float dt = vm.get_float(f);
    const float real = vm.get_float(f);
    vm.finish(f);
    auto& w = *vm.world;
    auto* effect = w.get_object(hud, "FadeEffect");
    if (!effect || !w.get_bool(effect, "bShowInGame")) return;
    const bool in = w.get_bool(hud, "bIsFadingIn");
    const float previous = w.get_float(hud, "FadeAmount");
    if (!in && previous <= 0.f) return;
    const float delta = std::min(.066f, w.get_bool(hud, "bUseRealTimeFade") ? real : dt);
    const char* duration = in ? "FadeInTime" : "FadeOutTime";
    const float seconds = w.get_float(hud, duration);
    const float step = seconds > 0.f ? delta / seconds : 1.f;
    const auto t = std::clamp(previous + (in ? step : -step), 0.f, 1.f);
    w.set_float(hud, "FadeAmount", t);
    if ((in && t == 1.f) || (!in && t == 0.f)) {
        if (in) w.set_bool(effect, "bShowInGame", false);
        auto* defaults = vm.linker().find_class("TdGame.TdHUD")->cdo;
        w.set_float(hud, duration, w.get_float(defaults, duration));
        const float latent = w.get_float(hud, "LatentFadeIn");
        const bool reverse = !in && latent > 0.f;
        auto* callback = field(hud->cls, reverse ? "__OnMaxFade__Delegate" : "__OnDoneFade__Delegate",
                               PropKind::Delegate);
        ScriptDelegate d;
        std::memcpy(&d, hud->props + callback->offset, sizeof d);
        if (d.object && !d.function.none()) {
            w.event(d.object, names().str(d.function).c_str());
            prop_destroy(callback, hud->props + callback->offset);
        }
        if (reverse) {
            w.set_bool(hud, "bIsFadingIn", true);
            w.set_float(hud, "FadeInTime", std::max(.0166f, latent));
            w.set_float(hud, "FadeOutTime", 0.f);
            w.set_float(hud, "LatentFadeIn", 0.f);
        }
        if (in) return;
    }
    auto* instance = w.get_object(hud, "FadeEffectMaterialInstance");
    if (!instance || instance->package) vm.fail(&f, "missing private HUD fade material");
    // PC 0x01267330 evaluates a cubic with zero tangents.
    set_material_scalar(instance, names().make("FadeInAmount"), t*t*(3.f - 2.f*t));
}

// 0x012b4f10: two hand sweeps, offset to either side of the body. The
// velocity projection extends the reach when running towards a wall.
uint8_t wall_contact(World& w, Object* pawn) {
    if (w.get_byte(pawn, "WeaponAnimState") == 3 || read_int(pawn, "Health") < 1 ||
        !w.get_object(pawn, "Controller")) return 0;
    const auto facing = w.get_rot(pawn, "Rotation");
    float dir[3];
    rot_to_vector(facing.pitch, facing.yaw, dir);
    auto dot = [&](Vec3 v) { return dir[0]*v.x + dir[1]*v.y + dir[2]*v.z; };
    const float reach = std::max(40.f, dot(w.get_vec(pawn, "Velocity")) * .7f * .4f);
    auto origin = w.get_vec(pawn, "Location");
    origin.z += w.get_byte(pawn, "MovementState") == 15 ? 26.f : 68.f;
    Vec3 normal{};
    auto hand = [&](float side, const char* field_name) {
        Vec3 start{origin.x - side*dir[1], origin.y + side*dir[0], origin.z};
        Vec3 end{start.x + dir[0]*reach, start.y + dir[1]*reach, start.z + dir[2]*reach};
        SweepHit hit;
        if (!collision_world()->line_trace(start, end, {2,2,5}, &hit) || dot(hit.normal) >= -.5f)
            return false;
        const float adjust = std::min(0.f, dir[2]) * 15.f;
        w.set_vec(pawn, field_name, {hit.location.x - dir[0]*adjust, hit.location.y - dir[1]*adjust,
                                      hit.location.z - dir[2]*adjust});
        normal = hit.normal;
        return true;
    };
    const bool right = hand(14.f, "AgainstWallRightHand");
    const bool left = hand(-14.f, "AgainstWallLeftHand");
    if (!left && !right) return 0;
    normal.z += .1f;
    const float scale = 1.f / detmath::sqrt(length_squared(normal));
    w.set_vec(pawn, "AgainstWallNormal", {normal.x*scale, normal.y*scale, normal.z*scale});
    if ((left && right) || equipment_type(w, pawn) == 1) return 1;
    return left ? 2 : 3;
}

void check_wall(Vm& vm, Frame& f, Object* pawn, uint8_t* result) {
    vm.finish(f);
    const auto state = wall_contact(*vm.world, pawn);
    if (result) *result = state;
}

void update_wall(Vm& vm, Frame& f, Object* pawn, uint8_t*) {
    vm.finish(f);
    auto& w = *vm.world;
    const auto contact = wall_contact(w, pawn);
    if (!contact) {
        if (w.get_byte(pawn, "MovementState") != 1) return;
        Array moves(pawn, "Moves", PropKind::Object);
        auto* walking = moves.values.num > 1 ? static_cast<Object**>(moves.values.data)[1] : nullptr;
        auto* base = vm.linker().find_class("TdGame.TdMove");
        if (!walking || !base || !base->cdo) vm.fail(&f, "missing walking look constraints");
        for (const char* name : {"MinLookConstraint", "MaxLookConstraint"})
            w.set_rot(walking, name, w.get_rot(base->cdo, name));
        return;
    }
    w.set_byte(pawn, "AgainstWallState", contact);
    w.set_timer(pawn, .15f, false, names().make("StopAgainstWall"), pawn);
    w.set_bool(pawn, "bConstrainLook", true);
    auto low = w.get_rot(pawn, "MinLookConstraint");
    auto high = w.get_rot(pawn, "MaxLookConstraint");
    low.pitch = -5000;
    high.pitch = 32768;
    w.set_rot(pawn, "MinLookConstraint", low);
    w.set_rot(pawn, "MaxLookConstraint", high);
}

void local_enemies(Vm& vm, Frame& f, Object* pc, uint8_t*) {
    uint8_t scratch[sizeof(Object*)]{};
    auto* out = vm.get_ref(f, scratch);
    vm.finish(f);
    Array list(pc, "LocalEnemies", PropKind::Struct);
    const auto* enemy = field(prop_struct_type(list.inner), "Enemy", PropKind::Object);
    const int count = list.values.num;
    int i = 0;
    vm.iterate(f, [&] {
        Object* other = nullptr;
        while (i < count && i < list.values.num) {
            std::memcpy(&other, list.at(i++) + enemy->offset, sizeof other);
            if (vm.world->is_live(other)) break;
            other = nullptr;
        }
        if (out) std::memcpy(out, &other, sizeof other);
        return other != nullptr;
    });
}

void maintain_enemies(Vm& vm, Frame& f, Object* pc, uint8_t*) {
    vm.finish(f);
    auto& w = *vm.world;
    auto* own = w.get_object(pc, "Pawn");
    auto* td = vm.linker().find_class("TdGame.TdPawn");
    if (!td) vm.fail(&f, "missing TdPawn class");
    const float now = w.get_float(w.world_info(), "TimeSeconds");
    Array list(pc, "LocalEnemies", PropKind::Struct);
    auto* type = prop_struct_type(list.inner);
    auto* enemy = field(type, "Enemy", PropKind::Object);
    auto* visible = field(type, "bVisible", PropKind::Bool);
    auto* cursor = field(pc->cls, "NextLocalEnemyToCheckLOS", PropKind::Int);
    int next = read_int(pc, "NextLocalEnemyToCheckLOS");
    auto target = [&](int i) {
        Object* a;
        std::memcpy(&a, list.at(i) + enemy->offset, sizeof a);
        return a;
    };
    auto recent = [&](Object* a, float limit) {
        return now - w.get_float(a, "LastRenderTime") < limit;
    };
    auto eligible = [&](Object* a) {
        return own && a != own && w.is_live(a) && read_int(a, "Health") > 0 &&
               w.get_object(a, "Controller") && recent(a, 1.f);
    };
    // 0x011c35c0: preserve per-entry visibility and network time across
    // ticks. Insert newcomers at the cursor, then test just one pawn.
    for (int i = 0; i < list.values.num;) {
        if (eligible(target(i))) { ++i; continue; }
        const int last = list.values.num - 1;
        std::memmove(list.at(i), list.at(i+1), size_t(last-i) * list.stride);
        list.resize(last);
        if (i < next) --next;
    }
    size_t index = 0;
    while (auto* actor = w.next_actor_of_class(td, &index)) {
        if (!eligible(actor)) continue;
        int i = 0;
        while (i < list.values.num && target(i) != actor) ++i;
        if (i != list.values.num) continue;
        if (next < 0 || next >= i) next = 0;
        list.resize(i + 1);
        std::memmove(list.at(next+1), list.at(next), size_t(i-next) * list.stride);
        std::memset(list.at(next), 0, list.stride);
        std::memcpy(list.at(next) + enemy->offset, &actor, sizeof actor);
    }
    if (list.values.num) {
        if (next < 0 || next >= list.values.num) next = 0;
        auto* other = target(next);
        bool seen = false;
        if (recent(other, .2f)) {
            auto* camera = w.get_object(pc, "PlayerCamera");
            if (!camera) vm.fail(&f, "no local camera for visibility query");
            auto* vt = field(camera->cls, "ViewTarget", PropKind::Struct);
            auto* pov = field(prop_struct_type(vt), "POV", PropKind::Struct);
            auto* loc = field(prop_struct_type(pov), "Location", PropKind::Struct);
            auto* origin = camera->props + vt->offset + pov->offset + loc->offset;
            if (!w.event_parms(pc, "LineOfSightTo", [&](Function* fn, uint8_t* args) {
                    std::memcpy(args + field(fn, "Other", PropKind::Object)->offset, &other, sizeof other);
                    std::memcpy(args + field(fn, "chkLocation", PropKind::Struct)->offset, origin, sizeof(Vec3));
                }, [&](Function* fn, const uint8_t* args) {
                    seen = bool_get(fn->return_prop, args + fn->return_prop->offset);
                }, true)) vm.fail(&f, "local visibility query failed");
        }
        bool_set(visible, list.at(next) + visible->offset, seen);
        next = (next + 1) % list.values.num;
    }
    std::memcpy(pc->props + cursor->offset, &next, sizeof next);
}
}  // namespace

void register_me_player_natives(Vm& vm) {
    const struct { const char* name; NativeFn fn; } entries[] = {
        {"TdGame.TdPawn.InitMoveObjects", init_moves},
        {"TdGame.TdPawn.GetMove", get_move},
        {"TdGame.TdPawn.IsInMove", is_in_move},
        {"TdGame.TdPawn.SyncLegMovement", sync_legs},
        {"TdGame.TdPawn.SetRootOffset", set_root_offset},
        {"TdGame.TdPawn.SetArmorDifficultyLevel", set_difficulty},
        {"TdGame.TdPawn.GetMobilityMultiplier", mobility},
        {"TdGame.TdPawn.GetWalkAcceleration", walk_acceleration},
        {"TdGame.TdPawn.UpdateVelocityVariables", velocity_variables},
        {"TdGame.TdPawn.UpdateWalkingState", walking_state},
        {"TdGame.TdPawn.RegenerateHealth", regenerate_health},
        {"TdGame.TdHUD.SetPostProcessVars", hud_post_process},
        {"TdGame.TdPlayerController.LocalEnemyActors", local_enemies},
        {"TdGame.TdPlayerPawn.GetMobilityMultiplier", mobility},
        {"TdGame.TdPlayerPawn.Update1pArms", update_arms},
        {"TdGame.TdPawn.GetWeaponType", get_equipment_type},
        {"TdGame.TdPlayerPawn.CheckAgainstWall", check_wall},
        {"TdGame.TdPlayerPawn.UpdateAgainstWall", update_wall},
        {"TdGame.TdSkeletalMeshComponent.FlushAnimSequenceTimeLine", flush_timeline},
        {"TdGame.TdSkeletalMeshComponent.FlushAnimSequenceWeightBoxes", flush_weights},
        {"Engine.SkeletalMeshComponent.AllAnimNodes", all_anim_nodes},
        {"Engine.AnimNodeAimOffset.SetActiveProfileByName", set_aim_profile},
        {"TdGame.TdAIManager.UpdatePlayerNavigationPoint", update_player_navigation},
        {"TdGame.TdPlayerController.MaintainEnemyList", maintain_enemies},
        {"Engine.PrimitiveComponent.SetOwnerNoSee", set_owner_no_see<false>},
        {"Engine.PrimitiveComponent.SetOwnerNoSeeWithShadow", set_owner_no_see<true>},
        {"Engine.WorldInfo.IsPlayInEditor", play_in_editor},
    };
    for (const auto& e : entries)
        if (!vm.register_native(e.name, e.fn))
            throw std::runtime_error(std::string("missing player declaration: ") + e.name);
}
}  // namespace amr
