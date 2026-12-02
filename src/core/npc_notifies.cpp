#include "npc_notifies.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>

#include "animtree.h"
#include "kismet.h"
#include "natives_engine.h"
#include "linker.h"
#include "names.h"
#include "objects.h"
#include "vm.h"
#include "props.h"
#include "world.h"

namespace amr {
namespace {

// One element of a struct array property.
struct Row {
    const Struct* type = nullptr;
    uint8_t* data = nullptr;

    explicit operator bool() const { return type && data; }
    Property* field(const char* name) const { return type ? type->find_prop(names().make(name)) : nullptr; }
    Object* object(const char* name) const {
        Property* p = field(name);
        if (!p || (p->pk != PropKind::Object && p->pk != PropKind::Component)) return nullptr;
        Object* value = nullptr;
        std::memcpy(&value, data + p->offset, sizeof value);
        return value;
    }
    void set_object(const char* name, Object* value) const {
        Property* p = field(name);
        if (p && (p->pk == PropKind::Object || p->pk == PropKind::Component))
            std::memcpy(data + p->offset, &value, sizeof value);
    }
    float real(const char* name) const {
        Property* p = field(name);
        float value = 0;
        if (p && p->pk == PropKind::Float) std::memcpy(&value, data + p->offset, sizeof value);
        return value;
    }
    void set_real(const char* name, float value) const {
        Property* p = field(name);
        if (p && p->pk == PropKind::Float) std::memcpy(data + p->offset, &value, sizeof value);
    }
    void set_flag(const char* name, bool value) const {
        if (Property* p = field(name); p && p->pk == PropKind::Bool)
            bool_set(p, data + p->offset, value);
    }
    int32_t integer(const char* name, int32_t fallback) const {
        Property* p = field(name);
        int32_t value = fallback;
        if (p && p->pk == PropKind::Int) std::memcpy(&value, data + p->offset, sizeof value);
        return value;
    }
    bool flag(const char* name) const {
        Property* p = field(name);
        return p && p->pk == PropKind::Bool && bool_get(p, data + p->offset);
    }
    // Element `index` of a struct-array field.
    Row element(const char* name, int32_t index) const {
        Property* p = field(name);
        if (!p || p->pk != PropKind::Array) return {};
        Property* inner = prop_inner(p);
        auto* items = reinterpret_cast<ScriptArray*>(data + p->offset);
        if (!inner || inner->pk != PropKind::Struct || !items->data || index < 0 || index >= items->num) return {};
        return {prop_struct_type(inner), static_cast<uint8_t*>(items->data) + size_t(index) * prop_element_stride(inner)};
    }
};

ScriptArray* array_of(World& world, Object* object, const char* name) {
    Property* p = object && object->props ? world.prop_of(object, name) : nullptr;
    return p && p->pk == PropKind::Array ? reinterpret_cast<ScriptArray*>(object->props + p->offset) : nullptr;
}

Row row(World& world, Object* object, const char* name, int32_t index) {
    Property* p = object && object->props ? world.prop_of(object, name) : nullptr;
    if (!p || p->pk != PropKind::Array) return {};
    Property* inner = prop_inner(p);
    auto* items = reinterpret_cast<ScriptArray*>(object->props + p->offset);
    if (!inner || inner->pk != PropKind::Struct || !items->data || index < 0 || index >= items->num) return {};
    return {prop_struct_type(inner), static_cast<uint8_t*>(items->data) + size_t(index) * prop_element_stride(inner)};
}

bool object_array_remove(World& world, Object* owner, const char* name, Object* item) {
    ScriptArray* items = array_of(world, owner, name);
    if (!items || !items->data) return false;
    auto** begin = static_cast<Object**>(items->data);
    auto** end = std::remove(begin, begin + items->num, item);
    if (end == begin + items->num) return false;
    array_resize(*items, int32_t(end - begin), sizeof(Object*));
    return true;
}

void object_array_add(World& world, Object* owner, const char* name, Object* item) {
    ScriptArray* items = array_of(world, owner, name);
    if (!items) return;
    const int32_t next = items->num;
    array_resize(*items, next + 1, sizeof(Object*));
    static_cast<Object**>(items->data)[next] = item;
}

void set_component(World& world, Object* owner, const char* name, Object* component) {
    Property* p = owner && owner->props ? world.prop_of(owner, name) : nullptr;
    if (p && (p->pk == PropKind::Component || p->pk == PropKind::Object))
        std::memcpy(owner->props + p->offset, &component, sizeof component);
}

Object* get_component(World& world, Object* owner, const char* name) {
    Property* p = owner && owner->props ? world.prop_of(owner, name) : nullptr;
    Object* component = nullptr;
    if (p && (p->pk == PropKind::Component || p->pk == PropKind::Object))
        std::memcpy(&component, owner->props + p->offset, sizeof component);
    return component;
}

int32_t int_field(World& world, Object* object, const char* name, int32_t fallback) {
    Property* p = object && object->props ? world.prop_of(object, name) : nullptr;
    if (!p || p->pk != PropKind::Int) return fallback;
    int32_t value = 0;
    std::memcpy(&value, object->props + p->offset, sizeof value);
    return value;
}

bool is_kynapse_pawn(World& world, Object* actor) {
    Class* cls = world.linker().find_class("AliceGame.AliceGameKynapsePawn");
    return actor && cls && actor->is_a(cls) && world.is_live(actor);
}

Object* exact_notify_weapon(World& world, Object* pawn, Object* notify) {
    Object* inventory = world.get_object(pawn, "InvManager");
    const auto* field = world.prop_of(notify, "WeaponClass");
    if (!inventory || !field || field->pk != PropKind::Class) return nullptr;
    Class* desired = nullptr;
    std::memcpy(&desired, notify->props + field->offset, sizeof desired);
    if (!desired) return nullptr;
    for (auto* item = world.get_object(inventory, "InventoryChain"); item;
         item = world.get_object(item, "Inventory"))
        if (item->cls == desired && world.is_live(item)) return item;
    return nullptr;
}

void npc_weapon_prepare_boundary(World& world, Object* owner, Object* notify) {
    const std::string where = "unresolved NPC weapon preparation 0x82AAC288 in " +
        notify->cls->path() + ".Notify at " +
        (notify->package ? notify->package->name() : std::string("<instance>")) + ":" +
        std::to_string(notify->export_index + 1);
    world.note_once(where);
    if (auto* kismet = world.kismet(); kismet && kismet->trace_enabled())
        kismet->trace_line(where + " owner=" + owner->path());
}

}  // namespace

bool npc_set_actor_hidden(World& world, Object* actor, bool hidden) {
    if (!actor || !world.is_live(actor) || world.get_bool(actor, "bHidden") == hidden) return false;
    world.set_bool(actor, "bHidden", hidden);
    world.set_bool(actor, "bNetDirty", true);
    world.note_once("NPC visibility: components are marked dirty without a render scene");
    return true;
}

void npc_set_pawn_hidden(World& world, Object* pawn, bool hidden) {
    if (!pawn || !world.is_live(pawn)) return;
    npc_set_actor_hidden(world, pawn, hidden);
    const bool pawn_hidden = world.get_bool(pawn, "bHidden");
    const ScriptArray* entries = array_of(world, pawn, "NPCAttachedActors");
    for (int32_t i = 0; entries && i < entries->num; ++i) {
        Object* actor = row(world, pawn, "NPCAttachedActors", i).object("AttachedActor");
        if (!actor || !world.is_live(actor) || world.get_bool(actor, "bHideIndependent")) continue;
        npc_set_actor_hidden(world, actor, pawn_hidden || world.get_bool(actor, "bHiddenBackup"));
    }
}

bool npc_set_attached_hidden(World& world, Object* pawn, int32_t index, bool hide) {
    if (!pawn || !world.is_live(pawn)) return false;
    Object* actor = row(world, pawn, "NPCAttachedActors", index).object("AttachedActor");
    if (!actor || !world.is_live(actor)) return false;
    const bool independent = world.get_bool(actor, "bHideIndependent");
    npc_set_actor_hidden(world, actor, independent ? hide : (hide || world.get_bool(pawn, "bHidden")));
    world.set_bool(actor, "bHiddenBackup", hide);
    return true;
}

bool npc_unattach_component(World& world, Object* pawn, int32_t index, Object* drop) {
    const Row slot = row(world, pawn, "NPCAttachmentComponentsArray", index);
    Object* mesh = slot ? slot.object("CurrentAttachmentMeshComponent") : nullptr;
    if (!mesh) return false;
    if (!drop) {
        // The host has no component world pose for attached meshes, so the
        // drop starts at the pawn pose (the reference's fallback branch).
        Class* cls = world.linker().find_class("AliceGame.AliceGameDropActor");
        std::string why;
        drop = cls ? world.spawn(cls, nullptr, Name{}, world.get_vec(pawn, "Location"),
                                 world.get_rot(pawn, "Rotation"), nullptr, &why) : nullptr;
        if (!drop) return false;
    }
    Object* asset = npc_attachment_ragdoll_asset(world, pawn, index);
    slot.set_object("CurrentDropActor", drop);
    object_array_remove(world, pawn, "Components", mesh);
    object_array_remove(world, pawn, "AllComponents", mesh);
    set_component(world, mesh, "ParentAnimComponent", nullptr);
    world.set_skeletal_attachment(mesh, nullptr);
    world.set_object(mesh, "Owner", drop);
    object_array_add(world, drop, "Components", mesh);
    set_component(world, drop, "SkelComp", mesh);
    slot.set_object("CurrentAttachmentMeshComponent", nullptr);
    const float ragdoll = slot.real("RagdollTime");
    slot.set_real("LeftRagdollTime", ragdoll < 0.0001f ? 2.f : ragdoll);
    npc_drop_play_ragdoll(world, drop, mesh, asset);
    return true;
}

Object* npc_attachment_ragdoll_asset(World& world, Object* pawn, int32_t index) {
    const Row slot = row(world, pawn, "NPCAttachmentComponentsArray", index);
    if (!slot) return nullptr;
    const Row option = slot.element("ComponentSkeletalMeshArray", slot.integer("CurrentAttachmentMeshComponentIndex", -1));
    return option ? option.object("RagdollPhysicsAsset") : nullptr;
}

void npc_drop_play_ragdoll(World& world, Object* drop, Object* mesh, Object* asset) {
    if (!drop || !world.is_live(drop) || !mesh) return;
    actor_set_physics(world, drop, 2);  // PHYS_Falling
    set_component(world, drop, "SkelComp", mesh);
    world.set_float(mesh, "PhysicsWeight", 1.f);
    world.set_bool(drop, "bCollideActors", true);
    world.set_bool(drop, "bBlockActors", false);
    world.set_object(mesh, "PhysicsAsset", asset);
    actor_set_physics(world, drop, 10);  // PHYS_RigidBody
    world.set_byte(mesh, "RBChannel", 16);  // RBCC_DeadPawn
    world.note_once("PlayRagdoll: no host rigid-body scene; the drop's motors, body unfix, wake, collision "
                    "filter and (0,0,3) linear velocity are not simulated");
}

void npc_fade_out_unattached(World& world, Object* pawn, int32_t index) {
    const Row slot = row(world, pawn, "NPCAttachmentComponentsArray", index);
    if (!slot) return;
    const float authored = slot.real("FadeOutTime");
    const float fade = authored < 0.0001f ? 3.f : authored;
    slot.set_real("LeftFadeOutTime", fade);
    if (!slot.flag("FadeOutAlpha")) {
        world.note_once("FadeOutUnattachedComponent: the material fade lane is not implemented");
        return;
    }
    Object* drop = slot.object("CurrentDropActor");
    Object* mesh = drop && world.is_live(drop) ? get_component(world, drop, "SkelComp") : nullptr;
    if (!mesh) return;
    primitive_enable_force_translucency(world, mesh, true, 0.f, fade, int_field(world, mesh, "TranslucencySortPriority", 0),
                                        false);
}

void npc_tick_unattached_components(World& world, Object* pawn, float dt) {
    const ScriptArray* slots = array_of(world, pawn, "NPCAttachmentComponentsArray");
    for (int32_t i = slots ? slots->num - 1 : -1; i >= 0; --i) {
        const Row slot = row(world, pawn, "NPCAttachmentComponentsArray", i);
        if (!slot) continue;
        if (const float ragdoll = slot.real("LeftRagdollTime"); ragdoll > 0.f) {
            const float left = ragdoll - dt;
            if (left < 0.0001f) {
                slot.set_real("LeftRagdollTime", -1.f);
                npc_fade_out_unattached(world, pawn, i);
            } else {
                slot.set_real("LeftRagdollTime", left);
            }
        }
        if (const float fade = slot.real("LeftFadeOutTime"); fade > 0.f) {
            const float left = fade - dt;
            slot.set_real("LeftFadeOutTime", left);
            if (left < 0.0001f) {
                Object* drop = slot.object("CurrentDropActor");
                if (drop && world.is_live(drop)) world.set_float(drop, "LifeSpan", 0.1f);
                if (i == 0) world.set_float(pawn, "LifeSpan", 1.f);
            }
        }
    }
}

float force_translucency_alpha(float alpha, float rate, float target, float delta) {
    if (!(delta > 0.f) || std::fabs(rate) <= 0.0001f) return alpha;
    const float next = alpha + rate * delta;
    return rate < 0.f ? std::max(next, target) : std::min(next, target);
}

AttachedAnim npc_play_attached_anim(World& world, Object* pawn, int32_t actor_id, int32_t anim_index) {
    if (!pawn || !world.is_live(pawn)) return AttachedAnim::NoActor;
    Object* actor = row(world, pawn, "NPCAttachedActors", actor_id).object("AttachedActor");
    if (!actor || !world.is_live(actor)) return AttachedAnim::NoActor;
    const Row config = row(world, actor, "AnimationParaConfigs", anim_index);
    if (!config) return AttachedAnim::BadIndex;
    const Property* blend = config.field("BlendNodeIndex");
    const int32_t slot = blend ? int32_t(config.data[blend->offset]) : -1;
    const ScriptArray* nodes = array_of(world, actor, "AnimBlendNodes");
    Object* node = nullptr;
    if (nodes && nodes->data && slot >= 0 && slot < nodes->num) node = static_cast<Object**>(nodes->data)[slot];
    if (!node) return AttachedAnim::NoNode;
    AnimTreeRuntime* runtime = animtree_runtime_for_object(world, node);
    if (!runtime || !runtime->play_config_anim(actor, *config.type, config.data, -1)) return AttachedAnim::Rejected;
    return AttachedAnim::Played;
}

bool npc_lock_targets_set(World& world, Object* pawn, int32_t index, bool set) {
    if (!pawn || !world.is_live(pawn)) return false;
    return world.event_parms(pawn, "LockTargetsSet", [&](Function* fn, uint8_t* parms) {
        for (Property* p : fn->own_props) {
            if (!(p->prop_flags & CPF_Parm)) continue;
            const std::string name = names().str(p->name);
            if (name == "Index" && p->pk == PropKind::Int) std::memcpy(parms + p->offset, &index, sizeof index);
            if (name == "Set" && p->pk == PropKind::Bool) bool_set(p, parms + p->offset, set);
        }
    });
}

bool npc_toggle_skeletal_control(World& world, Object* pawn, const char* control, bool active) {
    if (!pawn || !world.is_live(pawn)) return false;
    const Name name = names().make_split(control);
    return world.event_parms(pawn, "ToggleSkeletalControl", [&](Function* fn, uint8_t* parms) {
        for (Property* p : fn->own_props) {
            if (!(p->prop_flags & CPF_Parm)) continue;
            if (p->pk == PropKind::Name) std::memcpy(parms + p->offset, &name, sizeof name);
            if (p->pk == PropKind::Bool) bool_set(p, parms + p->offset, active);
        }
    });
}

Object* npc_toggle_attached_actor(World& world, Object* pawn, int32_t actor_id, bool active, int32_t hp) {
    if (!pawn || !world.is_live(pawn)) return nullptr;
    const Row slot = row(world, pawn, "NPCAttachedActors", actor_id);
    if (!slot) return nullptr;
    Object* actor = slot.object("AttachedActor");
    if (actor && !world.is_live(actor)) actor = nullptr;
    if (!actor && active) {
        Object* archetype = slot.object("AttachedActorArcheType");
        std::string why;
        actor = archetype ? world.spawn(archetype->cls, pawn, Name{}, world.get_vec(pawn, "Location"),
                                        world.get_rot(pawn, "Rotation"), archetype, &why) : nullptr;
        if (!actor) return nullptr;
        slot.set_object("AttachedActor", actor);
        world.set_object(actor, "Base", pawn);
        world.set_object(actor, "HostActor", pawn);
        if (Property* p = world.prop_of(actor, "ActorID"); p && p->pk == PropKind::Int)
            std::memcpy(actor->props + p->offset, &actor_id, sizeof actor_id);
        const Property* socket = slot.field("LockOnSocketIndex");
        if (Property* p = world.prop_of(actor, "LockOnSocketIndex"); socket && p && p->pk == PropKind::Int)
            std::memcpy(actor->props + p->offset, slot.data + socket->offset, sizeof(int32_t));
        world.note_once("Sphinx: attached actor receiver uses the pawn base without a skeletal socket transform");
    }
    if (!actor) return nullptr;
    world.set_bool(actor, "bIsAwake", active);
    if (active && hp > 0) {
        for (const char* field : {"HP", "FullHP"})
            if (Property* p = world.prop_of(actor, field); p && p->pk == PropKind::Int)
                std::memcpy(actor->props + p->offset, &hp, sizeof hp);
    }
    npc_lock_targets_set(world, pawn, int_field(world, actor, "LockOnSocketIndex", -1), active);
    return actor;
}

uint32_t no_damage_effect_word(uint32_t pawn_word, uint32_t node_word) {
    constexpr uint32_t mask = 0x7C000000u;
    pawn_word &= ~mask;
    if (!(node_word >> 31 & 1u)) return pawn_word;
    auto bit = [&](int source) { return node_word >> source & 1u; };
    return pawn_word | bit(29) << 30 | bit(28) << 29 | bit(27) << 28 | bit(27) << 27 | bit(25) << 26;
}

void npc_set_no_damage_effect(World& world, Object* pawn, bool master, bool vorpal, bool hobby_horse,
                              bool eye_staff, bool teapot, bool npc_project) {
    if (!pawn || !world.is_live(pawn)) return;
    // Retail packs a class's bools MSB-first in declaration order. The node
    // word is NoDamageEffect (31), then BlockVorpalBlade..BlockNPCProject
    // (30..26); the pawn word is EnableInjuredState (31), then the five
    // bSkipEffectWhen*Damaged flags (30..26). The repack reads node bits 29,
    // 28, 27, 27 and 25, so each skip flag takes the next weapon's Block flag,
    // TeapotCannon's takes its own, and NPCProject's reads the unused bit 25.
    static const char* const skip[] = {"bSkipEffectWhenVBDamaged", "bSkipEffectWhenHHDamaged",
                                       "bSkipEffectWhenESDamaged", "bSkipEffectWhenTCDamaged",
                                       "bSkipEffectWhenNPCProjectDamaged"};
    const bool block[] = {vorpal, hobby_horse, eye_staff, teapot, npc_project};
    uint32_t node_word = uint32_t(master) << 31;
    uint32_t pawn_word = 0;
    for (int i = 0; i < 5; ++i) {
        node_word |= uint32_t(block[i]) << (30 - i);
        pawn_word |= uint32_t(world.get_bool(pawn, skip[i])) << (30 - i);
    }
    pawn_word = no_damage_effect_word(pawn_word, node_word);
    for (int i = 0; i < 5; ++i) world.set_bool(pawn, skip[i], pawn_word >> (30 - i) & 1u);
}

void npc_set_shield_active(World& world, Object* pawn, int32_t index, bool active) {
    if (!is_kynapse_pawn(world, pawn)) return;
    const Row shield = row(world, pawn, "ShieldComponentsArray", index);
    if (shield) shield.set_flag("bInShield", active && shield.flag("bAvaliable"));
}

bool npc_is_shield_active(World& world, Object* pawn, int32_t index) {
    const Row shield = row(world, pawn, "ShieldComponentsArray", index);
    return shield && shield.flag("bAvaliable") && shield.flag("bInShield");
}

bool npc_can_shield(World& world, Object* pawn) {
    if (!is_kynapse_pawn(world, pawn)) return false;
    const auto* shields = array_of(world, pawn, "ShieldComponentsArray");
    for (int32_t i = 0; shields && i < shields->num; ++i)
        if (npc_is_shield_active(world, pawn, i)) return true;
    return false;
}

int32_t npc_random_range_socket(int32_t first, int32_t last, uint32_t (*draw)()) {
    const int64_t count = int64_t(last) - first + 1;
    return count > 1 ? int32_t(first + int64_t(draw() % uint64_t(count))) : first;
}

bool npc_native_notify(World& world, Object* owner, Object* notify) {
    if (!notify || !notify->cls) return false;
    const std::string cls = notify->cls->path();
    if (cls == "AliceGame.AliceAnimNotify_SetRootMotionMode") {
        if (!owner || !world.is_live(owner)) return true;
        // These families have matched notify clips. Other pawns keep their
        // existing locomotion adapter until its root-motion input is
        // qualified: RMM_Accel also transfers ownership of the physics tick.
        const auto qualified = [&](const char* path) {
            return owner->is_a(world.linker().find_class(path));
        };
        if (qualified("AliceGame.AliceGameDoomGrubPawn") ||
            qualified("AliceGame.AliceGameMadcapPawn") ||
            qualified("AliceGame.AliceGameEyePotPawn"))
            world.set_byte(get_component(world, owner, "Mesh"), "RootMotionMode",
                           world.get_byte(notify, "NewRMM"));
        return true;
    }
    if (cls == "AliceGame.AliceAnimNotify_NPCRangeFireLauch") {
        if (!is_kynapse_pawn(world, owner)) return true;
        Object* weapon = exact_notify_weapon(world, owner, notify);
        if (!weapon || !weapon->is_a(world.linker().find_class("AliceGame.WeaponForNPC"))) return true;
        auto write_index = [&](int32_t value) {
            if (Property* field = world.prop_of(weapon, "CurrentRangeAttackSocketIndex");
                field && field->pk == PropKind::Int)
                put_int(weapon->props + field->offset, value);
        };
        write_index(int_field(world, notify, "RangeAttackSocketIndex", 0));
        if (world.get_bool(notify, "bUseRandomSocket")) {
            const int32_t first = int_field(world, notify, "RandSocketIndexStart", 0);
            const int32_t last = int_field(world, notify, "RandSocketIndexEnd", 0);
            write_index(first);
            write_index(npc_random_range_socket(first, last, core_natives_random_draw));
        }
        // The lab supplied the range notify through this call, but not the
        // reflected preparation event identity. Do not call StartFire first.
        npc_weapon_prepare_boundary(world, owner, notify);
        return true;
    }
    if (cls == "AliceGame.AliceAnimNotify_TriggerRadiusDamage") {
        if (!owner || !owner->is_a(world.pawn_class()) || !world.is_live(owner) ||
            !get_component(world, owner, "Mesh")) return true;
        Object* weapon = exact_notify_weapon(world, owner, notify);
        if (!weapon || !weapon->is_a(world.linker().find_class("AliceGame.AliceGameWeaponBase"))) return true;
        npc_weapon_prepare_boundary(world, owner, notify);
        return true;
    }
    if (cls == "AliceGame.AliceAnimNotify_ToggleShield") {
        npc_set_shield_active(world, owner, int_field(world, notify, "ShieldIndex", -1),
                              world.get_bool(notify, "Active"));
        return true;
    }
    if (cls == "AliceGame.AliceAnimNotify_HidePawn") {
        if (!owner || !world.is_live(owner)) return true;
        const bool hide = world.get_bool(notify, "bHidePawn");
        if (is_kynapse_pawn(world, owner)) npc_set_pawn_hidden(world, owner, hide);
        else npc_set_actor_hidden(world, owner, hide);
        return true;
    }
    if (cls == "AliceGame.AliceAnimNotify_SetHideNPCAttachActor") {
        if (is_kynapse_pawn(world, owner))
            npc_set_attached_hidden(world, owner, int_field(world, notify, "ActorIndex", -1), world.get_bool(notify, "bHide"));
        return true;
    }
    if (cls == "AliceGame.AliceAnimNotify_UnattachNPCComponent") {
        const int32_t index = int_field(world, notify, "ComponentIndex", -1);
        if (is_kynapse_pawn(world, owner) && index >= 0) npc_unattach_component(world, owner, index);
        return true;
    }
    return false;
}

}  // namespace amr
