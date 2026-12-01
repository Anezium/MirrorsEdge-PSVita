#include "weapon_contact.h"

#include <algorithm>
#include <cstring>
#include <limits>

#include "animtree.h"
#include "detmath.h"
#include "collision.h"
#include "ue_math.h"

#include "kismet.h"
#include "props.h"
#include "world.h"

namespace amr {
namespace {

enum class Message : uint8_t { Active = 1, Deactive = 2, KeyPose = 3 };

struct MeleeQueue {
    ScriptArray* array = nullptr;
    Struct* type = nullptr;
    int32_t stride = 0;

    uint8_t* item(int32_t index) const {
        return static_cast<uint8_t*>(array->data) + size_t(index) * stride;
    }
    uint8_t* append(Message type_id) const {
        const int32_t next = array->num;
        array_resize(*array, next + 1, stride);
        uint8_t* row = item(next);
        row[type->find_prop(names().make("MeleeAttackMsg"))->offset] = uint8_t(type_id);
        return row;
    }
};

MeleeQueue queue_of(World& world, Object* weapon) {
    Property* prop = world.prop_of(weapon, "MeleeAttackMessageArray");
    Property* inner = prop && prop->pk == PropKind::Array ? prop_inner(prop) : nullptr;
    Struct* type = inner ? prop_struct_type(inner) : nullptr;
    if (!type || !weapon->props) return {};
    return {reinterpret_cast<ScriptArray*>(weapon->props + prop->offset),
            type, prop_element_stride(inner)};
}

void trace(World& world, Object* weapon, const char* message) {
    auto* kismet = kismet_instance(world);
    if (kismet && kismet->trace_enabled())
        kismet->trace_line("f" + std::to_string(world.frame()) + " melee " +
                           weapon->path() + " " + message);
}

void timed_message(Vm& vm, Frame& frame, Object* weapon, Message type) {
    const float time = vm.get_float(frame);
    vm.finish(frame);
    MeleeQueue queue = queue_of(*vm.world, weapon);
    if (!queue.array) vm.fail(&frame, "melee weapon has no command queue");
    Property* field = queue.type->find_prop(names().make("MsgTime"));
    std::memcpy(queue.append(type) + field->offset, &time, sizeof time);
}

void active_message(Vm& vm, Frame& frame, Object* weapon, uint8_t*) {
    MeleeQueue queue = queue_of(*vm.world, weapon);
    if (!queue.array) vm.fail(&frame, "melee weapon has no command queue");
    // Parse before appending, since script evaluation can itself call the weapon.
    std::vector<uint8_t> record(size_t(queue.stride));
    vm.get_struct(frame, record.data(), record.size());
    vm.finish(frame);
    const auto offset = queue.type->find_prop(names().make("MeleeAttackMsg"))->offset;
    record[offset] = uint8_t(Message::Active);
    std::memcpy(queue.append(Message::Active), record.data(), record.size());
}

void deactivate_message(Vm& vm, Frame& frame, Object* weapon, uint8_t*) {
    timed_message(vm, frame, weapon, Message::Deactive);
}
void key_pose_message(Vm& vm, Frame& frame, Object* weapon, uint8_t*) {
    timed_message(vm, frame, weapon, Message::KeyPose);
}

void copy_field(const Struct& type, const uint8_t* src, const char* field,
                Object& dest, const char* dest_field = nullptr) {
    Property* from = type.find_prop(names().make(field));
    Property* to = dest.cls->find_prop(names().make(dest_field ? dest_field : field));
    if (!from || !to || from->pk != to->pk || from->elem_size != to->elem_size) return;
    if (from->pk == PropKind::Bool) {
        bool_set(to, dest.props + to->offset, bool_get(from, src + from->offset));
    } else {
        std::memcpy(dest.props + to->offset, src + from->offset, size_t(from->elem_size));
    }
}

Object* notify_weapon(World& world, Object* pawn, Object* notify) {
    auto* inv = world.get_object(pawn, "InvManager");
    if (!inv) return nullptr;
    Object* selector = nullptr;
    if (auto* property = world.prop_of(notify, "WeaponClass"))
        std::memcpy(&selector, notify->props + property->offset, sizeof selector);
    auto* npc_class = world.linker().find_class("AliceGame.AliceGameKynapsePawn");
    if (selector && selector->kind == ObjKind::Class && pawn->is_a(npc_class)) {
        auto* want = static_cast<Class*>(selector);
        for (auto* item = world.get_object(inv, "InventoryChain"); item;
             item = world.get_object(item, "Inventory"))
            if (item->is_a(want)) return item;
    }
    return world.get_object(pawn, "Weapon");
}

template<class T> T field(const Struct* type, const uint8_t* data, const char* name) {
    T value{};
    Property* prop = type ? type->find_prop(names().make(name)) : nullptr;
    if (prop && data && prop->elem_size == sizeof value)
        std::memcpy(&value, data + prop->offset, sizeof value);
    return value;
}

Object* object_at(Object* object, const char* name, int32_t index) {
    if (!object || !object->props || index < 0) return nullptr;
    const auto array = field<ScriptArray>(object->cls, object->props, name);
    if (index >= array.num || !array.data) return nullptr;
    return static_cast<Object* const*>(array.data)[index];
}

struct Bounds {
    Vec3 min{}, max{};
    bool valid = false;
    void include(Vec3 p) {
        if (!valid) { min = max = p; valid = true; return; }
        min = {std::min(min.x, p.x), std::min(min.y, p.y), std::min(min.z, p.z)};
        max = {std::max(max.x, p.x), std::max(max.y, p.y), std::max(max.z, p.z)};
    }
};

Vec3 add(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 multiply(Vec3 a, float b) { return {a.x * b, a.y * b, a.z * b}; }

Name authored_weapon_socket(Object* pawn, Object* weapon) {
    auto* property = pawn->cls->find_prop(names().make("WeaponParas"));
    auto* inner = property ? prop_inner(property) : nullptr;
    auto* type = inner ? prop_struct_type(inner) : nullptr;
    if (!type) return {};
    auto rows = field<ScriptArray>(pawn->cls, pawn->props, "WeaponParas");
    for (int32_t i = 0; i < rows.num; ++i) {
        const auto* row = static_cast<const uint8_t*>(rows.data) + size_t(i) * prop_element_stride(inner);
        auto* candidate = field<Object*>(type, row, "WeaponClass");
        if (candidate && candidate->kind == ObjKind::Class && weapon->is_a(static_cast<Class*>(candidate)))
            return field<Name>(type, row, "DefaultAttachedSocketName");
    }
    return {};
}

bool physics_asset_bounds(World& world, Object* mesh_owner, Object* mesh, Object* asset,
                          std::vector<Bounds>& out, Object* attached_pawn = nullptr) {
    auto* tree = mesh ? animtree_runtime(world, mesh) : nullptr;
    if (!tree || !asset || !asset->props) return false;
    const auto bodies = field<ScriptArray>(asset->cls, asset->props, "BodySetup");
    if (!bodies.data || !bodies.num) return false;
    Vec3 actor_location = world.get_vec(mesh_owner, "Location");
    float mesh_scale = world.get_float(mesh, "Scale");
    if (mesh_scale == 0.f) mesh_scale = 1.f;
    mesh_scale *= world.get_float(mesh_owner, "DrawScale");
    if (mesh_scale == 0.f) mesh_scale = 1.f;
    const Vec3 component_scale = world.get_vec(mesh, "Scale3D");
    const Vec3 component_offset = world.get_vec(mesh, "Translation");
    Vec3 attachment_location{};
    Quat attachment_rotation{};
    float attachment_scale = 1.f;
    if (attached_pawn) {
        auto* parent = field<Object*>(attached_pawn->cls, attached_pawn->props, "Mesh");
        auto* actual_parent = field<Object*>(mesh->cls, mesh->props, "AttachedToSkelComponent");
        auto* parent_tree = parent ? animtree_runtime(world, parent) : nullptr;
        if (parent != actual_parent || !parent_tree ||
            !parent_tree->socket_transform(authored_weapon_socket(attached_pawn, mesh_owner),
                                          0, &attachment_location, nullptr, &attachment_rotation,
                                          &attachment_scale)) return false;
        Vec3 offset = world.get_vec(parent, "Translation");
        const Rot3 rot = world.get_rot(attached_pawn, "Rotation");
        float x[3], y[3], z[3];
        collision_rot_axes(rot.pitch, rot.yaw, rot.roll, x, y, z);
        attachment_location = add(attachment_location,
            {offset.x*x[0] + offset.y*y[0] + offset.z*z[0],
             offset.x*x[1] + offset.y*y[1] + offset.z*z[1],
             offset.x*x[2] + offset.y*y[2] + offset.z*z[2]});
    }

    for (int32_t b = 0; b < bodies.num; ++b) {
        auto* body = static_cast<Object**>(bodies.data)[b];
        if (!body || !body->props) continue;
        Vec3 bone;
        Quat rotation;
        const Name bone_name = field<Name>(body->cls, body->props, "BoneName");
        if (!tree->bone_transform(bone_name, attached_pawn ? 1 : 0, &bone, &rotation)) return false;
        Property* aggregate = body->cls->find_prop(names().make("AggGeom"));
        const Struct* type = aggregate ? prop_struct_type(aggregate) : nullptr;
        if (!type) return false;
        const uint8_t* base = body->props + aggregate->offset;
        const Vec3 local_bone{bone.x - actor_location.x, bone.y - actor_location.y, bone.z - actor_location.z};
        if (attached_pawn) {
            bone = add(attachment_location, quat_rotate(attachment_rotation,
                multiply(add(multiply(bone, mesh_scale), component_offset), attachment_scale)));
            rotation = quat_mul(attachment_rotation, rotation);
        } else {
            bone = add(actor_location, add(multiply(local_bone, mesh_scale), component_offset));
        }

        for (const char* family : {"BoxElems", "SphylElems", "SphereElems"}) {
            Property* array_prop = type->find_prop(names().make(family));
            Property* inner = array_prop ? prop_inner(array_prop) : nullptr;
            const Struct* shape = inner ? prop_struct_type(inner) : nullptr;
            if (!shape) return false;
            const auto array = field<ScriptArray>(type, base, family);
            for (int32_t i = 0; i < array.num; ++i) {
                const uint8_t* data = static_cast<const uint8_t*>(array.data) +
                                      size_t(i) * prop_element_stride(inner);
                struct Matrix { float values[16]; };
                const auto tm = field<Matrix>(shape, data, "TM");
                const float* m = tm.values;
                Bounds bounds;
                const auto world_point = [&](Vec3 p) {
                    const Vec3 local{m[0]*p.x + m[4]*p.y + m[8]*p.z + m[12],
                                     m[1]*p.x + m[5]*p.y + m[9]*p.z + m[13],
                                     m[2]*p.x + m[6]*p.y + m[10]*p.z + m[14]};
                    const Vec3 scaled{local.x * component_scale.x, local.y * component_scale.y,
                                      local.z * component_scale.z};
                    return add(bone, quat_rotate(rotation, multiply(scaled, mesh_scale * attachment_scale)));
                };
                if (std::strcmp(family, "BoxElems") == 0) {
                    const float x = .5f * field<float>(shape, data, "X");
                    const float y = .5f * field<float>(shape, data, "Y");
                    const float z = .5f * field<float>(shape, data, "Z");
                    for (float sx : {-x, x})
                        for (float sy : {-y, y})
                            for (float sz : {-z, z}) bounds.include(world_point({sx, sy, sz}));
                } else {
                    const float half = std::strcmp(family, "SphylElems") == 0
                        ? .5f * field<float>(shape, data, "Length") : 0.f;
                    const float radius = std::abs(mesh_scale * attachment_scale) * field<float>(shape, data, "Radius");
                    for (float z : {-half, half}) {
                        const Vec3 p = world_point({0, 0, z});
                        bounds.include({p.x - radius, p.y - radius, p.z - radius});
                        bounds.include({p.x + radius, p.y + radius, p.z + radius});
                    }
                }
                out.push_back(bounds);
            }
        }
        // Convex collision can affect a body's aggregate bounds as well.
        if (field<ScriptArray>(type, base, "ConvexElems").num != 0) return false;
    }
    return !out.empty();
}

bool cylinder_contact(World& world, Object* pawn, const Bounds& box) {
    auto* cylinder = field<Object*>(pawn->cls, pawn->props, "CylinderComponent");
    if (!cylinder) return false;
    const float r = world.get_float(cylinder, "CollisionRadius");
    const float h = world.get_float(cylinder, "CollisionHeight");
    const Vec3 center = world.get_vec(pawn, "Location");
    if (r <= 0.f || h <= 0.f || box.max.z < center.z - h || box.min.z > center.z + h)
        return false;
    const float dx = center.x - std::clamp(center.x, box.min.x, box.max.x);
    const float dy = center.y - std::clamp(center.y, box.min.y, box.max.y);
    return dx * dx + dy * dy <= r * r;
}

MeleeQueue hit_list(Object* tracker, const char* name) {
    if (!tracker || !tracker->props) return {};
    Property* property = tracker->cls->find_prop(names().make(name));
    Property* inner = property ? prop_inner(property) : nullptr;
    if (!inner) return {};
    return {reinterpret_cast<ScriptArray*>(tracker->props + property->offset),
            prop_struct_type(inner), prop_element_stride(inner)};
}

uint8_t* tracked_actor(const MeleeQueue& list, Object* actor) {
    for (int32_t i = 0; list.array && i < list.array->num; ++i)
        if (field<Object*>(list.type, list.item(i), "AttackActor") == actor) return list.item(i);
    return nullptr;
}

template<class T> void write_field(Struct* type, uint8_t* data, const char* name, T value) {
    if (auto* property = type->find_prop(names().make(name)))
        if (property->elem_size == sizeof value)
            std::memcpy(data + property->offset, &value, sizeof value);
}

void advance_tracker(Object* info, float dt) {
    for (const char* name : {"AttackActorList", "AttackPawnList"}) {
        const auto list = hit_list(info, name);
        for (int32_t i = 0; list.array && i < list.array->num; ++i) {
            auto* row = list.item(i);
            if (field<int32_t>(list.type, row, "LeftTriggerCount") <= 0) continue;
            const float time = field<float>(list.type, row, "LeftRetriggerTime") - dt;
            write_field(list.type, row, "LeftRetriggerTime", time < .0001f ? -1.f : time);
        }
    }
}

void project_body_knockback(World& world, Object* weapon, Object* target,
                            Vec3 owner_location, Vec3 victim_location, bool npc_attack) {
    Object* mesh = field<Object*>(target->cls, target->props, "Mesh");
    if (!mesh) return;
    bool knockback = false;
    const auto strength = world.get_byte(weapon, "CurrentDamageStrength");
    if (!world.event_parms(target, "ShouldDoKnockBack",
            [&](Function* fn, uint8_t* parms) { write_field(fn, parms, "DmgStrength", strength); },
            [&](Function* fn, const uint8_t* parms) {
                if (auto* p = fn->return_prop) knockback = bool_get(p, parms + p->offset);
            })) {
        world.note_once("MeleeAttackPawnCollisionCheck: victim knockback predicate is unavailable");
        return;
    }
    float scale = 0.f;
    float total_time = -1.f;
    Rot3 rotation{};
    if (knockback) {
        const float override_scale = world.get_float(target, "AbsKnockBackScale");
        const float override_time = world.get_float(target, "AbsKnockBackTotalTime");
        const int row = field<int32_t>(weapon->cls, weapon->props, "CurrentKnockBackParamID");
        if (override_scale > -.0001f && override_time > -.0001f) {
            scale = override_scale;
            total_time = override_time;
        } else if (!npc_attack && (row == 2 || row == 3)) {
            scale = row == 2 ? -130.f : -150.f;
            total_time = .9f;
        } else {
            world.note_once("MeleeAttackPawnCollisionCheck: selected knockback config is unavailable");
            return;
        }
        constexpr float units_per_rad = 65536.f / 6.28318530718f;
        rotation.yaw = ue_round(detmath::atan2(owner_location.y - victim_location.y,
                                             owner_location.x - victim_location.x) * units_per_rad);
    }
    // Project the mesh state for the ordinary planar W1 lanes. Displacement
    // remains the responsibility of the fake-root-motion movement consumer.
    world.set_float(mesh, "FakeRootMotionScale", scale);
    world.set_float(mesh, "FakeRootMotionTotalTime", total_time);
    world.set_float(mesh, "FakeRootMotionPreviousTime", 0.f);
    world.set_float(mesh, "FakeRootMotionCurrentTime", 0.f);
    write_field(mesh->cls, mesh->props, "FakeRootMotionPrecision", int32_t(10));
    const float half_yaw = float(rotation.yaw) * (3.14159265359f / 65536.f);
    const Quat front{0.f, 0.f, detmath::sin(half_yaw), detmath::cos(half_yaw)};
    write_field(mesh->cls, mesh->props, "FakeRootMotionFront", front);
    if (knockback) world.set_byte(mesh, "FakeRootMotionMode", 3);
    world.note_once("MeleeAttackPawnCollisionCheck: fake-root-motion displacement is not integrated");
}

bool dispatch_body_hit(World& world, Object* weapon, Object* owner, Object* target,
                       bool npc_attack) {
    Object* info = world.get_object(weapon, "MeleeAttackActorList");
    if (!info || info->outer != weapon) {
        Class* type = world.linker().find_class("AliceGame.AttackActorInfo");
        info = type ? world.new_subobject(type, weapon, nullptr) : nullptr;
        if (!info) return false;
        world.set_object(weapon, "MeleeAttackActorList", info);
    }
    const auto list = hit_list(info, "AttackPawnList");
    if (!list.array) return false;
    auto* row = tracked_actor(list, target);
    const int32_t count = row ? field<int32_t>(list.type, row, "LeftTriggerCount")
                              : field<int32_t>(weapon->cls, weapon->props, "MeleeAttackMaxTriggerCount");
    if (row && (count <= 0 || field<float>(list.type, row, "LeftRetriggerTime") >= .0001f)) return true;
    const auto other = hit_list(world.get_object(weapon, "RadiusAttackActorList"), "AttackPawnList");
    if (auto* r = tracked_actor(other, target))
        if (field<int32_t>(other.type, r, "LeftTriggerCount") > 0) return true;

    Object* damage_type = object_at(weapon, "InstantHitDamageTypes", 1);
    Object* controller = world.get_object(owner, "Controller");
    if (!damage_type || !controller) return false;
    const auto hit = world.get_vec(owner, "Location");
    const auto victim = world.get_vec(target, "Location");
    Vec3 delta{victim.x-hit.x, victim.y-hit.y, victim.z-hit.z};
    const float squared = delta.x*delta.x + delta.y*delta.y + delta.z*delta.z;
    Vec3 momentum = squared < 1e-8f ? Vec3{} : squared == 1.f ? delta
                                   : multiply(delta, 1.f / detmath::sqrt(squared));
    momentum.y = 0.f;

    int32_t damage = 0;
    const auto instant = field<ScriptArray>(weapon->cls, weapon->props, "InstantHitDamage");
    if (npc_attack) {
        if (instant.num < 2) return false;
        damage = ue_trunc(static_cast<float*>(instant.data)[1]);
    } else {
        const auto combo = world.get_byte(weapon, "CurrentComboState");
        const int32_t authored[] = {4,4,4,5,6,7};
        if (combo < 1 || combo > sizeof authored / sizeof authored[0]) return false;
        const int difficulty = ue_trunc(world.get_float(world.get_object(world.world_info(), "Game"), "GameDifficulty"));
        const float multipliers[] = {1.5f,1.f,1.f,.75f};
        if (difficulty < 0 || difficulty > 3) return false;
        damage = ue_trunc(authored[combo-1] * multipliers[difficulty]);
    }
    if (world.get_bool(target, "bInShield") ||
        field<ScriptArray>(target->cls, target->props, "ShieldComponentsArray").num > 0) {
        world.note_once("MeleeAttackPawnCollisionCheck: shield shape selection is not implemented");
        return false;
    }
    if (!row) {
        const auto i = list.array->num;
        array_resize(*list.array, i + 1, list.stride);
        row = list.item(i);
        write_field(list.type, row, "AttackActor", target);
    }
    write_field(list.type, row, "LeftTriggerCount", std::max(0, count - 1));
    write_field(list.type, row, "LeftRetriggerTime", world.get_float(weapon, "MeleeAttackRetriggerTime"));
    world.set_byte(target, "CurrentDmgStrength", world.get_byte(weapon, "CurrentDamageStrength"));
    project_body_knockback(world, weapon, target, hit, victim, npc_attack);
    const int32_t before = field<int32_t>(target->cls, target->props, "Health");
    const bool dispatched = world.event_parms(target, "TakeDamage", [&](Function* fn, uint8_t* parms) {
        write_field(fn, parms, "Damage", damage);
        write_field(fn, parms, "InstigatedBy", controller);
        write_field(fn, parms, "HitLocation", hit);
        write_field(fn, parms, "Momentum", momentum);
        write_field(fn, parms, "DamageType", damage_type);
        write_field(fn, parms, "DamageCauser", weapon);
    });
    const int32_t after = field<int32_t>(target->cls, target->props, "Health");
    trace(world, weapon, ("TakeDamage " + owner->path() + " -> " + target->path() +
                         " damage=" + std::to_string(damage) + " health=" +
                         std::to_string(before) + " -> " + std::to_string(after)).c_str());
    return dispatched;
}

void inspect_pawn_contacts(World& world, Object* weapon) {
    if (!world.get_bool(weapon, "bMeleeWeaponAbility")) return;
    Object* owner = world.get_object(weapon, "Owner");
    if (!owner || !world.is_live(owner) || !owner->is_a(world.pawn_class())) return;
    const float radius = world.get_float(weapon, "WeaponMeleeRange");
    if (!(radius > 0.f)) return;
    const Vec3 from = world.get_vec(owner, "Location");
    Class* npc = world.linker().find_class("AliceGame.AliceGameKynapsePawn");
    const bool npc_attack = owner->is_a(npc);
    std::vector<Object*> candidates;
    for (Object* target : world.actors()) {
        if (!target || target == owner || !target->is_a(world.pawn_class()) ||
            !world.is_live(target) || world.get_bool(target, "bHidden") ||
            field<int32_t>(target->cls, target->props, "Health") <= 0 ||
            (npc_attack && target->is_a(npc))) continue;
        const Vec3 to = world.get_vec(target, "Location");
        const Vec3 delta{from.x - to.x, from.y - to.y, from.z - to.z};
        if (delta.x*delta.x + delta.y*delta.y + delta.z*delta.z <= radius*radius)
            candidates.push_back(target);
    }
    std::vector<Bounds> attack;
    for (Object* target : candidates) {
        if (!world.is_live(target)) continue;
        if (world.get_byte(weapon, "SelfCollisionMode") != 1) {
            world.note_once("MeleeAttackPawnCollisionCheck: attacking mode requires a shape handler");
            return;
        }
        if (attack.empty()) {
            Object* mesh_owner = npc_attack ? owner : weapon;
            Object* mesh = field<Object*>(mesh_owner->cls, mesh_owner->props, "Mesh");
            const int32_t selected = field<int32_t>(weapon->cls, weapon->props, "CurrentCollisionPhysicsAssetID");
            Object* asset = object_at(weapon, "SelfCollisionPhysicsAsset", selected);
            if (!asset) asset = world.get_object(mesh, "PhysicsAsset");
            if (!physics_asset_bounds(world, mesh_owner, mesh, asset, attack, npc_attack ? nullptr : owner)) {
                world.note_once("MeleeAttackPawnCollisionCheck: selected attacking asset has no supported live bone bounds");
                return;
            }
        }
        const uint8_t mode = std::min(world.get_byte(weapon, "AttackCollisionMode"),
                                       world.get_byte(target, "PawnDamageCollisionModeFilter"));
        bool overlap = false;
        if (mode == 0) {
            for (const auto& shape : attack)
                if (cylinder_contact(world, target, shape)) { overlap = true; break; }
        } else if (mode == 1) {
            std::vector<Bounds> victim;
            Object* mesh = field<Object*>(target->cls, target->props, "Mesh");
            const int32_t index = field<int32_t>(target->cls, target->props, "CurrentCollisionPhysicsAssetID");
            Object* asset = object_at(target, "CollisionPhysicsAssets", index);
            if (!asset) asset = world.get_object(mesh, "PhysicsAsset");
            if (!asset) asset = world.get_object(world.get_object(mesh, "SkeletalMesh"), "PhysicsAsset");
            if (asset && !physics_asset_bounds(world, target, mesh, asset, victim)) {
                world.note_once("MeleeAttackPawnCollisionCheck: selected victim asset has no supported live bone bounds");
                return;
            }
            for (const auto& a : attack) {
                if (victim.empty()) overlap = cylinder_contact(world, target, a);
                for (const auto& v : victim) {
                    overlap = a.min.x <= v.max.x && a.max.x >= v.min.x &&
                              a.min.y <= v.max.y && a.max.y >= v.min.y &&
                              a.min.z <= v.max.z && a.max.z >= v.min.z;
                    if (overlap) break;
                }
                if (overlap) break;
            }
        } else {
            world.note_once("MeleeAttackPawnCollisionCheck: per-bone shapes are not implemented");
            return;
        }
        if (overlap) {
            trace(world, weapon, ("shape overlap " + owner->path() + " -> " + target->path()).c_str());
            if (!dispatch_body_hit(world, weapon, owner, target, npc_attack))
                world.note_once("MeleeAttackPawnCollisionCheck: body damage dispatch failed");
        }
    }
}

}  // namespace

bool weapon_melee_notify(World& world, Object* pawn, Object* notify) {
    if (!notify || !notify->cls ||
        notify->cls->path() != "AliceGame.AliceAnimNotify_ToggleMeleeAttackCollision") return false;
    Object* weapon = notify_weapon(world, pawn, notify);
    if (!weapon || !world.get_bool(weapon, "bMeleeWeaponAbility")) return true;
    const auto queue = queue_of(world, weapon);
    if (!queue.array) return true;
    const bool active = world.get_bool(notify, "Active");
    auto* row = queue.append(active ? Message::Active : Message::Deactive);
    if (active) {
        for (const char* name : {"AttackDamage", "WeaponAttackCollisionMode", "PawnAttackCollisionMode",
                                 "AttackPhysicsAssetConfigID", "KnockBackParamConfigID", "RetriggerTime",
                                 "MaxTriggerCount", "DmgStrength", "FFWaveform",
                                 "bNPCWeaponCanAttackOtherNPC", "DamageForNPCs", "ActivateOnWeaponHit"}) {
            Property* from = world.prop_of(notify, name);
            Property* to = queue.type->find_prop(names().make(name));
            if (!from || !to || from->pk != to->pk || from->elem_size != to->elem_size) continue;
            if (from->pk == PropKind::Bool)
                bool_set(to, row + to->offset, bool_get(from, notify->props + from->offset));
            else
                std::memcpy(row + to->offset, notify->props + from->offset, size_t(from->elem_size));
        }
    }
    trace(world, weapon, active ? "notify queues type 1" : "notify queues type 2");
    return true;
}

void weapon_melee_tick(World& world, Object* weapon, float dt) {
    const auto queue = queue_of(world, weapon);
    if (!queue.array) return;
    world.set_bool(weapon, "bNeedMeleeAttackCollisionCheckThisFrame", false);
    const auto msg_offset = queue.type->find_prop(names().make("MeleeAttackMsg"))->offset;
    for (int32_t i = 0; i < queue.array->num; ++i) {
        const uint8_t* row = queue.item(i);
        switch (Message(row[msg_offset])) {
        case Message::Active: {
            world.set_bool(weapon, "bMeleeAttackCollisionTestActive", true);
            world.set_bool(weapon, "bNeedMeleeAttackCollisionCheckThisFrame", true);
            copy_field(*queue.type, row, "WeaponAttackCollisionMode", *weapon, "SelfCollisionMode");
            copy_field(*queue.type, row, "PawnAttackCollisionMode", *weapon, "AttackCollisionMode");
            copy_field(*queue.type, row, "AttackPhysicsAssetConfigID", *weapon, "CurrentCollisionPhysicsAssetID");
            copy_field(*queue.type, row, "MaxTriggerCount", *weapon, "MeleeAttackMaxTriggerCount");
            copy_field(*queue.type, row, "RetriggerTime", *weapon, "MeleeAttackRetriggerTime");
            copy_field(*queue.type, row, "KnockBackParamConfigID", *weapon, "CurrentKnockBackParamID");
            copy_field(*queue.type, row, "DmgStrength", *weapon, "CurrentDamageStrength");
            if (Object* tracker = world.get_object(weapon, "MeleeAttackActorList"); tracker && tracker->outer == weapon)
                for (const char* name : {"AttackActorList", "AttackPawnList"})
                    if (auto list = hit_list(tracker, name); list.array) list.array->num = 0;
            const float authored_damage = field<float>(queue.type, row, "AttackDamage");
            const auto damage = field<ScriptArray>(weapon->cls, weapon->props, "InstantHitDamage");
            if (authored_damage > 0.f && damage.num > 1)
                static_cast<float*>(damage.data)[1] = authored_damage;
            trace(world, weapon, "tick consumes type 1");
            break;
        }
        case Message::Deactive:
            world.set_bool(weapon, "bMeleeAttackCollisionTestActive", false);
            trace(world, weapon, "tick consumes type 2");
            break;
        case Message::KeyPose:
            // The retail base weapon tick has no consumer for this record.
            trace(world, weapon, "tick discards type 3");
            break;
        }
    }
    queue.array->num = 0;
    if (Object* tracker = world.get_object(weapon, "MeleeAttackActorList"); tracker && tracker->outer == weapon)
        advance_tracker(tracker, dt);
    if (world.get_bool(weapon, "bMeleeAttackCollisionTestActive") ||
        world.get_bool(weapon, "bNeedMeleeAttackCollisionCheckThisFrame")) {
        inspect_pawn_contacts(world, weapon);
    }
}

void register_weapon_melee_natives(Vm& vm) {
    (void)vm.register_native("AliceGame.AliceGameWeaponBase.SendActiveMeleeAttackMessage", active_message);
    (void)vm.register_native("AliceGame.AliceGameWeaponBase.SendDeactiveMeleeAttackMessage", deactivate_message);
    (void)vm.register_native("AliceGame.AliceGameWeaponBase.SendKeyPoseMeleeAttackCollisionMessage", key_pose_message);
}

}  // namespace amr
