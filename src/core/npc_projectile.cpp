#include "npc_projectile.h"

#include <algorithm>
#include <cstring>
#include <string>

#include "actor_collision.h"
#include "animtree.h"
#include "kismet.h"
#include "movement.h"
#include "natives_kynapse.h"
#include "npc_notifies.h"
#include "ue_math.h"
#include "weapon_contact.h"
#include "world.h"

namespace amr {
namespace {
Vec3 add(Vec3 a, Vec3 b) { return {a.x+b.x, a.y+b.y, a.z+b.z}; }
Vec3 sub(Vec3 a, Vec3 b) { return {a.x-b.x, a.y-b.y, a.z-b.z}; }
Vec3 scale(Vec3 a, float b) { return {a.x*b, a.y*b, a.z*b}; }
float dot(Vec3 a, Vec3 b) { return a.x*b.x + a.y*b.y + a.z*b.z; }
Vec3 normal(Vec3 v) {
    const float squared = dot(v, v);
    if (squared < 1.e-8f) return {};
    return squared == 1.f ? v : scale(v, 1.f / detmath::sqrt(squared));
}

template<class T> T get(const Struct* type, const uint8_t* bytes, const char* name, T fallback = {}) {
    const auto* p = type ? type->find_prop(names().make(name)) : nullptr;
    if (p && bytes && p->elem_size == sizeof(T)) std::memcpy(&fallback, bytes + p->offset, sizeof(T));
    return fallback;
}
template<class T> void set(const Struct* type, uint8_t* bytes, const char* name, T value) {
    const auto* p = type ? type->find_prop(names().make(name)) : nullptr;
    if (p && bytes && p->elem_size == sizeof(T)) std::memcpy(bytes + p->offset, &value, sizeof(T));
}

template<class T> T read(Object* object, const char* name, T fallback = {}) {
    return object ? get<T>(object->cls, object->props, name, fallback) : fallback;
}

Object* array_object(Object* object, const char* name, int32_t index) {
    const auto array = read<ScriptArray>(object, name);
    return array.data && index >= 0 && index < array.num ? static_cast<Object* const*>(array.data)[index] : nullptr;
}

void trace(World& world, const std::string& line) {
    if (auto* kismet = world.kismet(); kismet && kismet->trace_enabled())
        kismet->trace_line("f" + std::to_string(world.frame()) + " NPC projectile " + line);
}

void reset_projectile(Vm& vm, Frame& frame, Object* weapon, uint8_t*) {
    Object* projectile = vm.get_object(frame);
    vm.finish(frame);
    if (!projectile) return;
    auto& world = *vm.world;
    auto* config = world.get_object(projectile, "ProjTrace");
    if (!config || !config->is_a(vm.linker().find_class("AliceGame.AliceGameProjectileTrace_CurveToDestNoXY")) ||
        !weapon->is_a(vm.linker().find_class("AliceGame.WeaponForNPC")))
        vm.fail(&frame, "unresolved projectile trace initializer outside the NPC CurveToDestNoXY lane");
    auto* shooter = world.get_object(weapon, "Instigator");
    if (!shooter) return;
    const auto* brain = kynapse_controller_brain(world, world.get_object(shooter, "Controller"));
    auto* target = brain ? brain->enemy : nullptr;
    auto position = world.get_vec(projectile, "Location");
    auto velocity = world.get_vec(projectile, "Velocity");
    const float max_distance = world.get_float(projectile, "MaxShotDist");
    const float speed = world.get_float(projectile, "Speed");
    Vec3 destination = add(position, scale(normal(velocity), max_distance));
    if (target && !world.event_parms(target, "GetTargetLocation", [&](Function* fn, uint8_t* parms) {
        // The cooked/native wrappers use Weapon or W as the first argument.
        for (auto* p : fn->own_props) {
            if ((p->prop_flags & CPF_Parm) && !(p->prop_flags & CPF_ReturnParm) && p->pk == PropKind::Object) {
                put_object(parms + p->offset, weapon);
                break;
            }
        }
    }, [&](Function* fn, const uint8_t* parms) {
        if (fn->return_prop) std::memcpy(&destination, parms + fn->return_prop->offset, sizeof(destination));
    }, true)) vm.fail(&frame, "EyePot target GetTargetLocation failed");

    const auto sockets = read<ScriptArray>(weapon, "RangeAttackSocketArray");
    const int32_t index = read<int32_t>(weapon, "CurrentRangeAttackSocketIndex", -1);
    const Name socket = sockets.data && index >= 0 && index < sockets.num ?
        static_cast<const Name*>(sockets.data)[index] : world.get_name(weapon, "RangeAttackSocket");
    Vec3 socket_location;
    Rot3 socket_rotation;
    if (animtree_world_socket(world, read<Object*>(shooter, "Mesh"), shooter, socket, &socket_location, &socket_rotation)) {
        world.event_parms(projectile, "SetLocation", [&](Function* fn, uint8_t* parms) {
            set(fn, parms, "NewLocation", socket_location);
        }, {}, true);
        position = world.get_vec(projectile, "Location");
        world.set_rot(projectile, "Rotation", socket_rotation);
        float vector[3];
        rot_to_vector(socket_rotation.pitch, socket_rotation.yaw, vector);
        velocity = scale({vector[0], vector[1], vector[2]}, speed);
    }
    if (!(speed > 0.f)) vm.fail(&frame, "NPC projectile trace has nonpositive RefSpeed");
    const auto initial = npc_projectile_trace_init(position, velocity, destination, speed, max_distance,
        world.get_bool(config, "bNeedUpdateAccelarationWhenInit"));
    world.set_bool(config, "bInRebounding", false);
    world.set_object(config, "TargetEnemyActor", target);
    world.set_float(config, "RefSpeed", speed);
    world.set_float(config, "FlightTime", initial.flight_time);
    world.set_vec(config, "DestLocation", initial.destination);
    world.set_vec(projectile, "Velocity", initial.velocity);
    world.set_vec(projectile, "Acceleration", initial.acceleration);
    world.set_float(projectile, "LifeSpan", initial.life_span);
    world.set_vec(projectile, "LastLocation", position);
    world.set_bool(projectile, "bInExplodeDamage", false);
    world.set_float(projectile, "RadiusDamageLeftTime", world.get_float(projectile, "RadiusDamageTime"));
    trace(world, "launch " + projectile->path() + " socket=" + names().str(socket) + " target=" +
          (target ? target->path() : "None") + " flight=" + std::to_string(initial.flight_time));
}

void get_target_location(Vm& vm, Frame& frame, Object* actor, uint8_t* result) {
    vm.get_object(frame);
    vm.get_bool(frame);
    vm.finish(frame);
    if (result) put_vec(result, vm.world->get_vec(actor, "Location"));
}

struct Tracker {
    ScriptArray* array = nullptr;
    Struct* type = nullptr;
    size_t stride = 0;
    uint8_t* item(int32_t i) const { return static_cast<uint8_t*>(array->data) + size_t(i)*stride; }
};

Tracker pawn_tracker(World& world, Object* projectile) {
    auto* info = world.get_object(projectile, "RangeAttackActorList");
    auto* prop = world.prop_of(info, "AttackPawnList");
    auto* elem = prop_inner(prop);
    auto* type = prop_struct_type(elem);
    if (!type || !info->props) return {};
    return {reinterpret_cast<ScriptArray*>(info->props + prop->offset), type, size_t(prop_element_stride(elem))};
}

bool body_overlap(World& world, Object* target, const ActorShape& shape, Vec3 last, Vec3 current) {
    if (world.get_byte(target, "PawnDamageCollisionModeFilter") >= 1u) {
        Object* mesh = read<Object*>(target, "Mesh");
        auto* asset = array_object(target, "CollisionPhysicsAssets", read<int32_t>(target, "CurrentCollisionPhysicsAssetID", -1));
        if (!asset) asset = world.get_object(mesh, "PhysicsAsset");
        if (!asset) asset = world.get_object(world.get_object(mesh, "SkeletalMesh"), "PhysicsAsset");
        if (asset && mesh) {
            std::vector<MeleeBounds> bodies;
            if (!weapon_melee_bounds(world, target, mesh, asset, bodies)) return false;
            for (const auto& bounds : bodies)
                if (npc_projectile_direct_overlap(last, current, bounds)) return true;
            return false;
        }
    }
    return shape.valid() && npc_projectile_direct_overlap(last, current,
        {sub(shape.location, shape.half_extent), add(shape.location, shape.half_extent), true});
}

void check_pawns(World& world, Object* projectile, Object* shooter, Vec3 last, Vec3 current, float dt) {
    const auto tracker = pawn_tracker(world, projectile);
    if (!tracker.array || !shooter) return;
    for (int32_t i = 0; i < tracker.array->num; ++i) {
        auto* item = tracker.item(i);
        const float remaining = get<float>(tracker.type, item, "LeftRetriggerTime") - dt;
        set(tracker.type, item, "LeftRetriggerTime", remaining < .0001f ? -1.f : remaining);
    }
    auto* npc_class = world.linker().find_class("AliceGame.AliceGameKynapsePawn");
    auto* player_class = world.linker().find_class("Engine.PlayerController");
    const auto candidates = world.actors();
    for (auto* target : candidates) {
        if (!world.is_live(target) || !target->is_a(world.pawn_class()) ||
            !world.get_bool(target, "bCollideActors") || world.get_bool(target, "bHidden") ||
            read<int32_t>(target, "Health") <= 0) continue;
        const bool npc = target->is_a(npc_class);
        const auto* receiver = world.get_object(target, "Controller");
        if (!npc_projectile_class_admitted(target == shooter, read<int32_t>(projectile, "bNPCProjectileHitNPC") != 0,
                                           npc, receiver && receiver->is_a(player_class))) continue;
        uint8_t* entry = nullptr;
        for (int32_t i = 0; i < tracker.array->num; ++i) {
            auto* item = tracker.item(i);
            if (get<Object*>(tracker.type, item, "AttackActor") == target) { entry = item; break; }
        }
        if (entry && (get<int32_t>(tracker.type, entry, "LeftTriggerCount") <= 0 ||
                      get<float>(tracker.type, entry, "LeftRetriggerTime") >= .0001f)) continue;
        const auto shape = actor_shape(world, target);
        if (!body_overlap(world, target, shape, last, current)) continue;
        if (world.get_bool(target, "bInShield") || npc_can_shield(world, target)) {
            trace(world, "unresolved NPC projectile shield 0x82AE88F8 target=" + target->path());
            return;
        }
        const Vec3 direction = normal(world.get_vec(projectile, "Velocity"));
        const Vec3 hit_normal = scale(direction, -1.f);
        world.set_bool(projectile, "bAITouch", true);
        if (!world.event_parms(projectile, "Touch", [&](Function* fn, uint8_t* parms) {
            set(fn, parms, "Other", target);
            set(fn, parms, "OtherComp", shape.component);
            set(fn, parms, "HitLocation", current);
            set(fn, parms, "HitNormal", hit_normal);
        })) return;
        if (!entry) {
            const int32_t index = tracker.array->num;
            array_resize(*tracker.array, index+1, tracker.stride);
            entry = tracker.item(index);
            set(tracker.type, entry, "AttackActor", target);
            set(tracker.type, entry, "LeftTriggerCount", read<int32_t>(projectile, "RadiusAttackMaxTriggerCount", 1));
        }
        set(tracker.type, entry, "LeftTriggerCount", get<int32_t>(tracker.type, entry, "LeftTriggerCount")-1);
        set(tracker.type, entry, "LeftRetriggerTime", world.get_float(projectile, "RadiusAttackRetrigerTime"));
        world.set_byte(target, "CurrentDmgStrength", world.get_byte(projectile, "DamageStrength"));
        const int32_t damage = npc_projectile_direct_damage(world.get_float(projectile, "Damage"),
            read<int32_t>(projectile, "DamageForNPCs", -1), npc);
        auto* controller = world.get_object(shooter, "Controller");
        auto* damage_type = read<Object*>(projectile, "MyDamageType");
        const Vec3 momentum = scale(direction, world.get_float(projectile, "MomentumTransfer"));
        world.event_parms(target, "TakeDamage", [&](Function* fn, uint8_t* parms) {
            set(fn, parms, "Damage", damage);
            set(fn, parms, "DamageAmount", damage);
            set(fn, parms, "EventInstigator", controller);
            set(fn, parms, "InstigatedBy", controller);
            set(fn, parms, "HitLocation", current);
            set(fn, parms, "Momentum", momentum);
            set(fn, parms, "DamageType", damage_type);
            set(fn, parms, "DamageCauser", projectile);
        });
        trace(world, "TakeDamage " + target->path() + " raw=" + std::to_string(damage));
        if (!world.is_live(projectile) || world.get_bool(projectile, "bInExplodeDamage")) break;
    }
}
}  // namespace

NpcProjectileTraceInit npc_projectile_trace_init(Vec3 position, Vec3 velocity, Vec3 destination,
                                                 float speed, float max_distance, bool accelerate) {
    const Vec3 segment = scale(normal({velocity.x, velocity.y, 0.f}), max_distance);
    const float squared = dot(segment, segment);
    const float along = squared > 0.f ? std::clamp(dot(sub(destination, position), segment) / squared, 0.f, 1.f) : 0.f;
    const Vec3 projected = add(position, scale(segment, along));
    destination.x = projected.x;
    destination.y = projected.y;
    const Vec3 displacement = sub(destination, position);
    const float alignment = dot(normal(velocity), normal(displacement));
    if (alignment > .0001f) velocity = {velocity.x/alignment, velocity.y/alignment, velocity.z/alignment};
    const float distance = detmath::sqrt(dot(displacement, displacement));
    const float time = distance / speed;
    const Vec3 acceleration = accelerate && time > .0001f ?
        sub(scale(displacement, 2.f/(time*time)), scale(velocity, 2.f/time)) : Vec3{};
    return {destination, velocity, acceleration, time, time + (max_distance-distance > .0001f ? 2.f : .2f)};
}

float npc_projectile_flight_time(float previous, float dt) { return previous - dt; }

bool npc_projectile_direct_overlap(Vec3 last, Vec3 current, const MeleeBounds& target) {
    MeleeBounds segment;
    segment.include(last);
    segment.include(current);
    return melee_bounds_overlap(segment, target);
}

bool npc_projectile_class_admitted(bool instigator, bool hit_npc, bool npc, bool player) {
    return !instigator && (player || (hit_npc && npc));
}

int32_t npc_projectile_direct_damage(float ordinary, int32_t npc_override, bool npc) {
    return npc && npc_override >= 0 ? npc_override : int32_t(ordinary);
}

void register_npc_projectile_natives(Vm& vm) {
    vm.register_native("AliceGame.AliceGameWeapon.ResetProjectileInitPara", reset_projectile);
    vm.register_native("Engine.Actor.GetTargetLocation", get_target_location);
}

void tick_npc_projectile(World& world, Object* projectile, float dt) {
    constexpr uint8_t phys_projectile = 6;
    if (world.get_bool(projectile, "bInExplodeDamage")) {
        trace(world, "unresolved NPC projectile radius admission at TickSpecial 0x82AE54E0");
        return;
    }
    if (dt > 0.f && world.get_byte(projectile, "Physics") == phys_projectile) {
        auto velocity = world.get_vec(projectile, "Velocity");
        velocity = add(velocity, scale(world.get_vec(projectile, "Acceleration"), dt));
        const float limit = world.get_float(projectile, "MaxSpeed");
        if (limit > 0.f && dot(velocity, velocity) > limit*limit) velocity = scale(normal(velocity), limit);
        world.set_vec(projectile, "Velocity", velocity);
        const Vec3 position = world.get_vec(projectile, "Location");
        const Vec3 next = add(position, scale(velocity, dt));
        CollisionHit hit;
        ActorLineTrace policy{projectile, ActorTraceTargets::World};
        policy.complex = world.get_bool(projectile, "bCollideComplex");
        const auto query = policy.geometry_query();
        auto* geometry = collision_world();
        const bool blocked = geometry && world.get_bool(projectile, "bCollideWorld") &&
            geometry->line_trace(position, next, actor_shape(world, projectile).half_extent, &hit,
                                 nullptr, -2.f, false, SweepContact::Any, &query);
        world.set_vec(projectile, "Location", blocked ? hit.location : next);
        if (blocked) {
            if (!world.event_parms(projectile, "HitWall", [&](Function* fn, uint8_t* parms) {
                set(fn, parms, "HitNormal", hit.normal);
                auto* wall = hit.source == CollisionSource::Bsp || !hit.actor ? world.world_info() : hit.actor;
                set(fn, parms, "Wall", wall);
                set(fn, parms, "WallComp", hit.component);
            })) return;
        }
    }
    if (!world.is_live(projectile)) return;
    if (auto* trace_config = world.get_object(projectile, "ProjTrace"); trace_config && !world.get_bool(trace_config, "bInRebounding"))
        world.set_float(trace_config, "FlightTime", npc_projectile_flight_time(world.get_float(trace_config, "FlightTime"), dt));
    if (!world.get_bool(projectile, "bInExplodeDamage")) {
        check_pawns(world, projectile, world.get_object(projectile, "Instigator"),
                    world.get_vec(projectile, "LastLocation"), world.get_vec(projectile, "Location"), dt);
    }
    world.set_vec(projectile, "LastLocation", world.get_vec(projectile, "Location"));
}
}  // namespace amr
