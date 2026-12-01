#include "weapon_contact.h"

#include <algorithm>
#include <cstring>
#include <limits>

#include "animtree.h"
#include "detmath.h"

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

bool physics_asset_bounds(World& world, Object* mesh_owner, Object* mesh, Object* asset,
                          Bounds& out) {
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
    for (int32_t b = 0; b < bodies.num; ++b) {
        auto* body = static_cast<Object**>(bodies.data)[b];
        if (!body || !body->props) continue;
        Vec3 bone;
        Quat rotation;
        const Name bone_name = field<Name>(body->cls, body->props, "BoneName");
        if (!tree->bone_transform(bone_name, 0, &bone, &rotation)) return false;
        Property* aggregate = body->cls->find_prop(names().make("AggGeom"));
        const Struct* type = aggregate ? prop_struct_type(aggregate) : nullptr;
        if (!type) return false;
        const uint8_t* base = body->props + aggregate->offset;
        const Vec3 local_bone{bone.x - actor_location.x, bone.y - actor_location.y, bone.z - actor_location.z};
        bone = add(actor_location, add(multiply(local_bone, mesh_scale), component_offset));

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
                const auto world_point = [&](Vec3 p) {
                    const Vec3 local{m[0]*p.x + m[4]*p.y + m[8]*p.z + m[12],
                                     m[1]*p.x + m[5]*p.y + m[9]*p.z + m[13],
                                     m[2]*p.x + m[6]*p.y + m[10]*p.z + m[14]};
                    const Vec3 scaled{local.x * component_scale.x, local.y * component_scale.y,
                                      local.z * component_scale.z};
                    return add(bone, quat_rotate(rotation, multiply(scaled, mesh_scale)));
                };
                if (std::strcmp(family, "BoxElems") == 0) {
                    const float x = .5f * field<float>(shape, data, "X");
                    const float y = .5f * field<float>(shape, data, "Y");
                    const float z = .5f * field<float>(shape, data, "Z");
                    for (float sx : {-x, x})
                        for (float sy : {-y, y})
                            for (float sz : {-z, z}) out.include(world_point({sx, sy, sz}));
                } else {
                    const float half = std::strcmp(family, "SphylElems") == 0
                        ? .5f * field<float>(shape, data, "Length") : 0.f;
                    const float radius = std::abs(mesh_scale) * field<float>(shape, data, "Radius");
                    for (float z : {-half, half}) {
                        const Vec3 p = world_point({0, 0, z});
                        out.include({p.x - radius, p.y - radius, p.z - radius});
                        out.include({p.x + radius, p.y + radius, p.z + radius});
                    }
                }
            }
        }
        // Convex collision can affect a body's aggregate bounds as well.
        if (field<ScriptArray>(type, base, "ConvexElems").num != 0) return false;
    }
    return out.valid;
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

void inspect_pawn_contacts(World& world, Object* weapon) {
    if (!world.get_bool(weapon, "bMeleeWeaponAbility")) return;
    Object* owner = world.get_object(weapon, "Owner");
    if (!owner || !world.is_live(owner) || !owner->is_a(world.pawn_class())) return;
    const float radius = world.get_float(weapon, "WeaponMeleeRange");
    if (!(radius > 0.f)) return;
    const Vec3 from = world.get_vec(owner, "Location");
    Class* npc = world.linker().find_class("AliceGame.AliceGameKynapsePawn");
    const bool npc_attack = owner->is_a(npc);
    Bounds attack;
    for (Object* target : world.actors()) {
        if (!target || target == owner || !target->is_a(world.pawn_class()) ||
            !world.is_live(target) || world.get_bool(target, "bHidden") ||
            field<int32_t>(target->cls, target->props, "Health") <= 0 ||
            (npc_attack && target->is_a(npc))) continue;
        const Vec3 to = world.get_vec(target, "Location");
        const Vec3 delta{from.x - to.x, from.y - to.y, from.z - to.z};
        if (delta.x*delta.x + delta.y*delta.y + delta.z*delta.z > radius*radius) continue;

        if (world.get_byte(weapon, "SelfCollisionMode") != 1) {
            world.note_once("MeleeAttackPawnCollisionCheck: attacking mode requires a shape handler");
            return;
        }
        if (!attack.valid) {
            Object* mesh_owner = npc_attack ? owner : weapon;
            Object* mesh = field<Object*>(mesh_owner->cls, mesh_owner->props, "Mesh");
            const int32_t selected = field<int32_t>(weapon->cls, weapon->props, "CurrentCollisionPhysicsAssetID");
            Object* asset = object_at(weapon, "SelfCollisionPhysicsAsset", selected);
            if (!asset) asset = world.get_object(mesh, "PhysicsAsset");
            if (!physics_asset_bounds(world, mesh_owner, mesh, asset, attack)) {
                world.note_once("MeleeAttackPawnCollisionCheck: selected attacking asset has no supported live bone bounds");
                return;
            }
        }
        const uint8_t mode = std::min(world.get_byte(weapon, "AttackCollisionMode"),
                                       world.get_byte(target, "PawnDamageCollisionModeFilter"));
        bool overlap = false;
        if (mode == 0) {
            overlap = cylinder_contact(world, target, attack);
        } else if (mode == 1) {
            Bounds victim;
            Object* mesh = field<Object*>(target->cls, target->props, "Mesh");
            const int32_t index = field<int32_t>(target->cls, target->props, "CurrentCollisionPhysicsAssetID");
            Object* asset = object_at(target, "CollisionPhysicsAssets", index);
            if (!asset) asset = world.get_object(mesh, "PhysicsAsset");
            if (!asset) asset = world.get_object(world.get_object(mesh, "SkeletalMesh"), "PhysicsAsset");
            if (asset && !physics_asset_bounds(world, target, mesh, asset, victim)) {
                world.note_once("MeleeAttackPawnCollisionCheck: selected victim asset has no supported live bone bounds");
                return;
            }
            overlap = victim.valid
                ? attack.min.x <= victim.max.x && attack.max.x >= victim.min.x &&
                  attack.min.y <= victim.max.y && attack.max.y >= victim.min.y &&
                  attack.min.z <= victim.max.z && attack.max.z >= victim.min.z
                : cylinder_contact(world, target, attack);
        } else {
            world.note_once("MeleeAttackPawnCollisionCheck: per-bone shapes are not implemented");
            return;
        }
        if (overlap) {
            trace(world, weapon, ("shape overlap " + owner->path() + " -> " + target->path()).c_str());
            world.note_once("MeleeAttackPawnCollisionCheck: accepted damage dispatch is not implemented");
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

void weapon_melee_tick(World& world, Object* weapon) {
    const auto queue = queue_of(world, weapon);
    if (!queue.array) return;
    world.set_bool(weapon, "bNeedMeleeAttackCollisionCheckThisFrame", false);
    const auto msg_offset = queue.type->find_prop(names().make("MeleeAttackMsg"))->offset;
    for (int32_t i = 0; i < queue.array->num; ++i) {
        const uint8_t* row = queue.item(i);
        switch (Message(row[msg_offset])) {
        case Message::Active:
            world.set_bool(weapon, "bMeleeAttackCollisionTestActive", true);
            world.set_bool(weapon, "bNeedMeleeAttackCollisionCheckThisFrame", true);
            copy_field(*queue.type, row, "WeaponAttackCollisionMode", *weapon, "SelfCollisionMode");
            copy_field(*queue.type, row, "PawnAttackCollisionMode", *weapon, "AttackCollisionMode");
            copy_field(*queue.type, row, "AttackPhysicsAssetConfigID", *weapon, "CurrentCollisionPhysicsAssetID");
            copy_field(*queue.type, row, "MaxTriggerCount", *weapon, "MeleeAttackMaxTriggerCount");
            copy_field(*queue.type, row, "RetriggerTime", *weapon, "MeleeAttackRetriggerTime");
            copy_field(*queue.type, row, "KnockBackParamConfigID", *weapon, "CurrentKnockBackParamID");
            trace(world, weapon, "tick consumes type 1");
            break;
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
