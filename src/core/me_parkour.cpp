#include "me_parkour.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <string>

#include "actor_collision.h"
#include "animtree.h"
#include "audio_runtime.h"
#include "me_world.h"
#include "movement.h"
#include "natives_engine.h"
#include "particle_life.h"
#include "props.h"
#include "ue_math.h"

namespace amr {
namespace {
// GOG 41238 DefaultInput.ini, gameplay clauses of GBA_* only. Keep the
// face-button aliases used by MeHud; move ReactionTime to the logical R2.
constexpr struct Binding {
    MeButton button;
    const char* press;
    const char* release;
} bindings[] = {
    {MeL1, "Jump", "StopJump"},
    {MeL2, "Crouch", "StopCrouch"},
    {MeR1, "LookBehind", nullptr},
    {MeR2, "AttemptReactionTime", nullptr},
    {MeCross, "UsePress", "UseRelease"},
    {MeSquare, "AttackPress", "AttackRelease"},
    {MeTriangle, "PressedSwitchWeapon", "ReleasedSwitchWeapon"},
    {MeCircle, "LookAtPress", "LookAtRelease"},
    {MeStart, nullptr, "PauseGame"},
};

void is_ok_to_jump(Vm& vm, Frame& f, Object*, uint8_t* result) {
    vm.finish(f);
    // 0x011ac0f0 calls 0x011f3620, which returns zero. In StartMove
    // this gates NotifyJump, not CanDoMove or the launch impulse.
    const uint32_t value = 0;
    if (result) std::memcpy(result, &value, sizeof value);
}

Object* component(World& w, Object* owner, const char* key) {
    auto* p = w.prop_of(owner, key);
    Object* object = nullptr;
    if (p && p->pk == PropKind::Component && owner->props)
        std::memcpy(&object, owner->props + p->offset, sizeof object);
    return object;
}

void offset_mesh_xy(Vm& vm, Frame& f, Object* pawn, uint8_t*) {
    Vec3 offset{};
    vm.get_struct(f, &offset, sizeof offset);
    const bool world_space = vm.get_bool(f);
    vm.finish(f);
    auto& w = *vm.world;
    if (world_space) {
        const auto r = w.get_rot(pawn, "Rotation");
        float x[3], y[3], z[3];
        rot_axes(r.pitch, r.yaw, r.roll, x, y, z);
        offset = {offset.x * x[0] + offset.y * x[1] + offset.z * x[2],
                  offset.x * y[0] + offset.y * y[1] + offset.z * y[2], 0};
    }
    // 0x012ba050 clamps the accumulated offset, not the input vector.
    for (const auto* key : {"Mesh1p", "Mesh3p"}) {
        auto* mesh = component(w, pawn, key);
        if (!mesh) continue;
        auto t = w.get_vec(mesh, "Translation");
        t.x = std::clamp(t.x + offset.x, -32.f, 32.f);
        t.y = std::clamp(t.y + offset.y, -32.f, 32.f);
        w.set_vec(mesh, "Translation", t);
    }
}

void set_target_mesh_z(Vm& vm, Frame& f, Object* pawn, uint8_t*) {
    const float target = vm.get_float(f);
    const bool force = vm.get_bool(f);
    vm.finish(f);
    auto& w = *vm.world;
    w.set_float(pawn, "TargetMeshTranslationZ", target);
    if (!force) return;
    // 0x012b1610 -> 0x012ba240: apply the same delta to both views,
    // clamping each translation separately to target +/- 24.
    auto* first = component(w, pawn, "Mesh1p");
    auto* third = component(w, pawn, "Mesh3p");
    if (!first && !third) vm.fail(&f, "SetTargetMeshZ without a player mesh");
    const float dz = target - w.get_vec(first ? first : third, "Translation").z;
    for (auto* mesh : {first, third}) {
        if (!mesh) continue;
        auto t = w.get_vec(mesh, "Translation");
        t.z = std::clamp(t.z + dz, target - 24.f, target + 24.f);
        w.set_vec(mesh, "Translation", t);
    }
}

// 0x012b1a40 switches on the slot type, not the active move number.
constexpr struct Slot { const char* first; const char* third; } slots[] = {
    {"CustomCannedNode1p", "CustomCannedNode3p"},
    {"CustomCannedUpperBodyNode1p", "CustomCannedUpperBodyNode3p"},
    {"CustomFullBodyNode1p", "CustomFullBodyNode3p"},
    {"CustomFullBodyDirNode1p", "CustomFullBodyDirNode3p"},
    {"CustomUpperBodyNode1p", "CustomUpperBodyNode3p"},
    {"CustomLowerBodyNode1p", "CustomLowerBodyNode3p"},
    {"CustomCameraNode", nullptr},
    {"CustomWeaponNode1p", "CustomWeaponNode3p"},
    {nullptr, "CustomFaceNode"},
};

void get_custom_animation(Vm& vm, Frame& f, Object* pawn, uint8_t* result) {
    const auto type = vm.get_byte(f);
    vm.finish(f);
    auto& w = *vm.world;
    Object* seq = nullptr;
    if (type < std::size(slots)) {
        const bool first = component(w, pawn, "Mesh") == component(w, pawn, "Mesh1p");
        const auto* key = first ? slots[type].first : slots[type].third;
        if (auto* node = key ? w.get_object(pawn, key) : nullptr)
            if (auto* rt = animtree_runtime_for_object(w, node)) seq = rt->custom_sequence(node);
    }
    if (result) std::memcpy(result, &seq, sizeof seq);
}

void play_custom_anim(Vm& vm, Frame& f, Object* pawn, uint8_t*) {
    const auto type = vm.get_byte(f);
    const auto name = vm.get_name(f);
    const float rate = vm.get_float(f);
    const float in = vm.get_float(f);
    const float out = vm.get_float(f);
    const bool loop = vm.get_bool(f);
    const bool override_anim = vm.get_bool(f);
    const bool motion = vm.get_bool(f);
    const bool rotation = vm.get_bool(f);
    vm.finish(f);
    if (type >= std::size(slots)) return;
    auto& w = *vm.world;
    auto play = [&](const char* key, const char* mesh) {
        if (!key) return;
        auto* node = w.get_object(pawn, key);
        if (!node) return;
        auto* rt = animtree_runtime_for_object(w, node);
        if (!rt) vm.fail(&f, "missing animation runtime for " + node->path());
        // 0x012baa50 sets root options only after successful slot playback.
        if (!rt->play_custom_anim(node, name, rate, in, out, loop, override_anim, 0.f)) return;
        auto* seq = rt->custom_sequence(node);
        if (!seq) vm.fail(&f, "missing custom animation sequence");
        const auto options = [&](const char* field, uint8_t option) {
            auto* p = w.prop_of(seq, field);
            if (p && p->pk == PropKind::Byte && p->size() == 3)
                std::memset(seq->props + p->offset, option, 3);
        };
        const bool active = component(w, pawn, "Mesh") == component(w, pawn, mesh);
        options("RootBoneOption", motion && active ? 2 : 0);
        options("RootRotationOption", rotation ? 2 : 1);
        w.set_bool(seq, "bCauseActorAnimEnd", true);
        w.set_bool(node, "bIsPlayingCustomAnim", true);
    };
    play(slots[type].first, "Mesh1p");
    play(slots[type].third, "Mesh3p");
}

bool movement_hit(World& w, Object* pawn, Vec3 start, Vec3 end, Vec3 extent,
                  uint32_t flags, SweepHit& hit) {
    ActorLineTrace policy{pawn, ActorTraceTargets::Blocking};
    policy.flags = flags;
    auto query = policy.geometry_query();
    query.material = true;
    const auto filter = blocking_volume_trace_filter(pawn, flags);
    query.filter = &filter;
    bool found = collision_world()->line_trace(start, end, extent, &hit, nullptr, -2.f,
                                               false, SweepContact::Any, &query);
    SweepHit actor;
    if (actor_trace(w, pawn, start, end, extent, true, &actor, &policy) &&
        (!found || actor.time < hit.time)) {
        hit = actor;
        found = true;
    }
    // Two-sided ALC3 rays retain the triangle's winding. TdMove needs
    // the contact facing the cast origin (the vent and rail have opposite
    // winding to their walkable side).
    if (found && hit.normal.x * (end.x - start.x) + hit.normal.y * (end.y - start.y) +
                 hit.normal.z * (end.z - start.z) > 0.f)
        hit.normal = {-hit.normal.x, -hit.normal.y, -hit.normal.z};
    return found;
}

void movement_trace(Vm& vm, Frame& f, Object* move, uint8_t* result) {
    uint8_t place[sizeof(Vec3)]{}, normal[sizeof(Vec3)]{};
    auto* out_place = vm.get_ref(f, place);
    auto* out_normal = vm.get_ref(f, normal);
    Vec3 end{}, start{}, extent{};
    vm.get_struct(f, &end, sizeof end);
    vm.get_struct(f, &start, sizeof start);
    vm.get_struct(f, &extent, sizeof extent);
    const bool closest = vm.get_bool(f);
    vm.finish(f);
    auto& w = *vm.world;
    auto* pawn = w.get_object(move, "PawnOwner");
    if (!pawn || !collision_world()) vm.fail(&f, "MovementTrace needs pawn and collision");
    SweepHit hit;
    // 0x011f9760 uses 0x22ce + 0x200 when FindClosest is supplied and true.
    const uint32_t found = movement_hit(w, pawn, start, end, extent, closest ? 0x24ce : 0x22ce, hit);
    if (found) {
        std::memcpy(out_place, &hit.location, sizeof hit.location);
        std::memcpy(out_normal, &hit.normal, sizeof hit.normal);
    }
    if (result) std::memcpy(result, &found, sizeof found);
}

void is_overlapping(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    auto* other = vm.get_object(f);
    vm.finish(f);
    auto& w = *vm.world;
    const uint32_t hit = self != other && w.is_live(self) && w.is_live(other) &&
                         shapes_overlap(actor_shape(w, self), actor_shape(w, other));
    if (result) std::memcpy(result, &hit, sizeof hit);
}

void landing_surface(Vm& vm, Frame& f, Object* move, uint8_t* result) {
    vm.finish(f);
    auto& w = *vm.world;
    auto* pawn = w.get_object(move, "PawnOwner");
    auto* cylinder = component(w, pawn, "CylinderComponent");
    if (!cylinder || !collision_world()) vm.fail(&f, "landing needs cylinder and collision");
    // 0x011f9fc0: only a near-horizontal contact with a soft material
    // counts. Height and skill-roll eligibility belong to Landing.StartMove.
    const Vec3 pos = w.get_vec(pawn, "Location");
    Vec3 end = pos;
    end.z -= w.get_float(cylinder, "CollisionHeight") + 20.f;
    SweepHit hit;
    uint32_t soft = 0;
    if (movement_hit(w, pawn, pos, end, {5.f, 5.f, 5.f}, 0x24c6, hit) && hit.normal.z > .9f) {
        auto* phys = hit.producer_phys_material;
        if (!phys) phys = w.get_object(hit.material_interface, "PhysMaterial");
        auto* property = w.get_object(phys, "PhysicalMaterialProperty");
        if (w.get_bool(property, "bEnableSoftLanding")) {
            w.set_bool(move, "bLastLandingWasOnSoftObject", true);
            auto* material = hit.material_interface;
            if (material && material->is_a(w.linker().find_class("Engine.MaterialInstance")))
                w.set_object(move, "SoftLandingMaterialInstance", material);
            soft = 1;
        }
    }
    if (result) std::memcpy(result, &soft, sizeof soft);
}

void play_sound(Vm& vm, Frame& f, Object* actor, uint8_t*) {
    auto* cue = vm.get_object(f);
    vm.get_bool(f);  // replication
    vm.get_bool(f);
    vm.get_bool(f);  // stop with owner
    Vec3 position{};
    vm.get_struct(f, &position, sizeof position);
    const bool use_position = vm.last_parm_given();
    vm.get_bool(f);
    // v536 has a seventh optional parameter (bPlayOnSelf). The landing
    // script supplies two explicit empty parms after the sound location.
    vm.get_bool(f);
    vm.finish(f);
    if (auto* audio = audio_instance(vm))
        audio->actor_play_sound(actor, cue, use_position ? &position : nullptr, use_position, nullptr);
}

void move_actor(Vm& vm, Frame& f, Object* actor, uint8_t* result) {
    Vec3 delta{};
    vm.get_struct(f, &delta, sizeof delta);
    vm.finish(f);
    auto& w = *vm.world;
    uint32_t moved = 0;
    if (w.is_live(actor)) {
        const auto pos = w.get_vec(actor, "Location");
        Vec3 end{pos.x + delta.x, pos.y + delta.y, pos.z + delta.z};
        auto* cylinder = component(w, actor, "CylinderComponent");
        if (cylinder && collision_world() && w.get_bool(actor, "bCollideWorld")) {
            const float radius = w.get_float(cylinder, "CollisionRadius");
            const float height = w.get_float(cylinder, "CollisionHeight");
            const auto filter = blocking_volume_trace_filter(actor);
            LineTraceQuery query{};
            query.filter = &filter;
            SweepHit hit;
            if (collision_world()->sweep_cylinder(pos, end, radius, height, &hit, &delta, &query))
                end = hit.location;
            // EnlargeCollision calls Move twice. The second delta is
            // -Floor*MaxStepHeight. Walking stores the contact *point* in
            // Floor, but this script needs the measured contact normal.
            const auto& info = pawn_movement_info(actor);
            if (info.on_floor) w.set_vec(actor, "Floor", info.floor_normal);
        }
        w.set_vec(actor, "Location", end);
        moved = end.x != pos.x || end.y != pos.y || end.z != pos.z;
    }
    if (result) std::memcpy(result, &moved, sizeof moved);
}

Object* move_at(World& w, Object* pawn, uint8_t index) {
    auto* p = w.prop_of(pawn, "Moves");
    if (!p || p->pk != PropKind::Array || prop_element_stride(prop_inner(p)) != sizeof(Object*))
        return nullptr;
    ScriptArray moves;
    std::memcpy(&moves, pawn->props + p->offset, sizeof moves);
    return moves.data && index < moves.num ? static_cast<Object**>(moves.data)[index] : nullptr;
}

Object* active_move(World& w, Object* pawn) {
    return move_at(w, pawn, w.get_byte(pawn, "MovementState"));
}

// Keep the history on the live pawn, never on its CDO or in a global map.
struct SpeedSamples {
    float* times;
    float* distances;
    int32_t& cursor;
    int count;
    float window;

    SpeedSamples(World& w, Object* pawn)
        : times(nullptr), distances(nullptr), cursor(integer(w, pawn, "ASSlotPointer")),
          count(integer(w, pawn, "ASPollSlots")), window(w.get_float(pawn, "ASFilterTime")) {
        if (count <= 0 || count > 4096 || !(window > 0) || cursor < 0 || cursor >= count)
            throw std::runtime_error("invalid TdPawn speed history");
        auto values = [&](const char* key) {
            auto* p = w.prop_of(pawn, key);
            if (!p || p->pk != PropKind::Array || !prop_inner(p) || prop_inner(p)->pk != PropKind::Float)
                throw std::runtime_error("invalid TdPawn speed array");
            auto& a = *reinterpret_cast<ScriptArray*>(pawn->props + p->offset);
            if (a.num != count) array_resize(a, count, sizeof(float));
            if (!a.data || a.num != count) throw std::runtime_error("cannot allocate TdPawn speed history");
            return static_cast<float*>(a.data);
        };
        times = values("ASTimeData");
        distances = values("ASDistanceData");
    }

    static int32_t& integer(World& w, Object* pawn, const char* name) {
        auto* p = w.prop_of(pawn, name);
        if (!p || p->pk != PropKind::Int) throw std::runtime_error("invalid TdPawn poll index");
        return *reinterpret_cast<int32_t*>(pawn->props + p->offset);
    }

    float average(float duration) const {
        // 0x012ba620 sums whole slots, starting at the current cursor.
        const int slots = int(count * std::clamp(duration, 0.f, window) / window);
        float t = 0, d = 0;
        for (int i = 0, j = cursor; i < slots; ++i, j = j ? j - 1 : count - 1) {
            t += times[j];
            d += distances[j];
        }
        return t > 0 ? d / t : 0;
    }
};

void sample_speed(World& w, Object* pawn, float dt) {
    SpeedSamples samples(w, pawn);
    float interval = w.get_float(pawn, "ASPollInterval");
    if (interval <= 0) {
        interval = samples.window / samples.count;
        w.set_float(pawn, "ASPollInterval", interval);
    }
    const float t = w.get_float(pawn, "ASPollTimer") + dt;
    const auto v = w.get_vec(pawn, "Velocity");
    const float d = w.get_float(pawn, "ASDistanceAccum") +
                    (w.get_bool(pawn, "bGoingForward") ? detmath::sqrt(v.x * v.x + v.y * v.y) * dt : 0.f);
    // 0x012bee40 commits on strictly greater-than, then advances the ring.
    if (t > interval) {
        samples.times[samples.cursor] = t;
        samples.distances[samples.cursor] = d;
        samples.cursor = (samples.cursor + 1) % samples.count;
        w.set_float(pawn, "AverageSpeed", samples.average(samples.window));
    }
    w.set_float(pawn, "ASPollTimer", t > interval ? 0 : t);
    w.set_float(pawn, "ASDistanceAccum", t > interval ? 0 : d);
}

void average_speed(Vm& vm, Frame& f, Object* pawn, uint8_t* result) {
    const float duration = vm.get_float(f);
    vm.finish(f);
    const float speed = SpeedSamples(*vm.world, pawn).average(duration);
    if (result) std::memcpy(result, &speed, sizeof speed);
}

bool can_do_move(World& w, Object* move) {
    if (!move) return false;
    bool allowed = false;
    return w.event_parms(move, "CanDoMove", {}, [&](Function* fn, const uint8_t* args) {
        auto* p = fn->return_prop;
        if (p && p->pk == PropKind::Bool) allowed = bool_get(p, args + p->offset);
    }) && allowed;
}

int signed_yaw(int yaw) {
    const int wrapped = yaw & 65535;
    return wrapped >= 32768 ? wrapped - 65536 : wrapped;
}

bool set_move(World& w, Object* pawn, uint8_t index) {
    return w.event_parms(pawn, "SetMove", [&](Function* fn, uint8_t* args) {
        auto* p = fn->find_prop(names().make("NewMove"));
        if (!p || p->pk != PropKind::Byte) throw std::runtime_error("unexpected TdPawn.SetMove ABI");
        args[p->offset] = index;
    }) && w.get_byte(pawn, "MovementState") == index;
}

bool request_move(World& w, Object* pawn, uint8_t index) {
    return can_do_move(w, move_at(w, pawn, index)) && set_move(w, pawn, index);
}

float relative_extent(float base, float x, float y) {
    const float dominant = std::max(std::fabs(x), std::fabs(y));
    return base * (1.f + .8284270167350769f * dominant *
                           detmath::sqrt(std::max(0.f, 1.f - dominant * dominant)));
}

void calculate_relative_extent(Vm& vm, Frame& f, Object* move, uint8_t* result) {
    const float base = vm.get_float(f);
    vm.finish(f);
    auto& w = *vm.world;
    auto n = w.get_vec(w.get_object(move, "PawnOwner"), "MoveNormal");
    const float len = detmath::sqrt(n.x * n.x + n.y * n.y);
    // 0x011f3f1a returns just the excess. IntoGrab adds CollisionRadius.
    const float extent = len ? relative_extent(base, n.x / len, n.y / len) - base : 0.f;
    if (result) std::memcpy(result, &extent, sizeof extent);
}

void set_active_move(Vm& vm, Frame& f, Object* node, uint8_t* result) {
    const int32_t index = vm.get_int(f);
    const bool force = vm.get_bool(f);
    vm.finish(f);
    auto& w = *vm.world;
    auto* active = w.prop_of(node, "ActiveChildIndex");
    auto* children = w.prop_of(node, "Children");
    if (!node || node->package || !active || active->pk != PropKind::Int ||
        !children || children->pk != PropKind::Array) vm.fail(&f, "invalid live TdAnimNodeBlendList");
    int32_t previous;
    ScriptArray list;
    std::memcpy(&previous, node->props + active->offset, sizeof previous);
    std::memcpy(&list, node->props + children->offset, sizeof list);
    uint32_t changed = 0;
    if (index >= 0 && index < list.num && (force || previous != index)) {
        auto* rt = animtree_runtime_for_object(w, node);
        if (rt && rt->set_active_child(node, index, force ? 0.f : w.get_float(node, "BlendTime"))) {
            std::memcpy(node->props + active->offset, &index, sizeof index);
            changed = 1;
        }
    }
    if (result) std::memcpy(result, &changed, sizeof changed);
}

void check_legs(Vm& vm, Frame& f, Object* move, uint8_t* result) {
    vm.finish(f);
    auto& w = *vm.world;
    auto* pawn = w.get_object(move, "PawnOwner");
    const auto pos = w.get_vec(pawn, "Location");
    const auto n = w.get_vec(pawn, "MoveNormal");
    const auto shape = actor_shape(w, pawn);
    const float half_width = w.get_float(move, "HandPlantExtentCheckWidth") * .5f;
    const float radius = relative_extent(shape.half_extent.x, n.x, n.y);
    // 0x011f7f40: try a support cast at the feet, then higher up the wall
    // before selecting the free-hang type.
    uint8_t free = 1;
    for (float height : {pos.z - shape.half_extent.z,
                         pos.z + shape.half_extent.z - w.get_float(move, "HangFreeZDistanceCheck")}) {
        SweepHit hit;
        Vec3 start{pos.x, pos.y, height};
        Vec3 end{pos.x - n.x * (radius + 32.f), pos.y - n.y * (radius + 32.f), height};
        if (movement_hit(w, pawn, start, end, {half_width, half_width, half_width}, 0x224ce, hit)) {
            const float dx = hit.location.x - pos.x, dy = hit.location.y - pos.y;
            w.set_float(move, "DistanceToWallFromFeet", std::max(0.f, detmath::sqrt(dx*dx + dy*dy) - radius));
            free = 0;
            break;
        }
    }
    if (result) *result = free;
}

void hanging_free(Vm& vm, Frame& f, Object* move, uint8_t* result) {
    vm.finish(f);
    auto& w = *vm.world;
    // 0x011f2e90: sloped ledges use the supported animation.
    const uint32_t free = w.get_byte(move, "GrabType") == 1 && !w.get_bool(move, "bSlopedLedge");
    if (result) std::memcpy(result, &free, sizeof free);
}

void exclusion_volume(Vm& vm, Frame& f, Object*, uint8_t* result) {
    Vec3 loc{};
    vm.get_struct(f, &loc, sizeof loc);
    vm.finish(f);
    auto& w = *vm.world;
    const auto* cls = w.linker().find_class("TdGame.TdMovementExclusionVolume");
    Object* found = nullptr;
    ActorShape point;
    point.kind = ActorShape::Kind::Box;
    point.location = loc;
    if (cls) {
        for (auto* a : w.actors()) {
            if (a && a->is_a(cls) && shapes_overlap(point, actor_shape(w, a))) {
                found = a;
                break;
            }
        }
    }
    if (result) std::memcpy(result, &found, sizeof found);
}

// The out struct contains pointers and packed bools. Its offsets differ
// between host and Vita, so don't marshal a C++ copy of LedgeHitInfo.
template<bool Side>
void find_wall(Vm& vm, Frame& f, Object* move, uint8_t* result) {
    uint8_t side = Side ? vm.get_byte(f) : 0;
    auto& w = *vm.world;
    auto* pawn = w.get_object(move, "PawnOwner");
    auto* type = static_cast<Struct*>(vm.linker().find("TdGame.TdPawn.LedgeHitInfo", "ScriptStruct"));
    uint8_t tmp[128]{};
    if (!type || type->props_size > int(sizeof tmp)) vm.fail(&f, "unexpected LedgeHitInfo");
    auto* out = vm.get_ref(f, tmp);
    vm.finish(f);
    if (result) std::memset(result, 0, Side ? sizeof(uint32_t) : 1);
    const auto pos = w.get_vec(pawn, "Location");
    const auto yaw = w.get_rot(pawn, "Rotation").yaw;
    const float x = UeMath::get().cos_u(yaw), y = UeMath::get().sin_u(yaw);
    const auto shape = actor_shape(w, pawn);
    const float radius = shape.half_extent.x;
    const auto v = w.get_vec(pawn, "Velocity");
    float reach = w.get_float(move, Side ? "WallRunningStrafeCheckDistance" : "WallRunningForwardCheckDistance");
    if (!Side) {
        const float base = w.get_float(pawn, "SpeedMaxBaseVelocity");
        const float range = w.get_float(pawn, "GroundSpeed") - base;
        const float speed = detmath::sqrt(v.x*v.x + v.y*v.y);
        if (range > 0) reach *= 1 + (w.get_float(move, "ContextMoveDistanceMultiplier") - 1) *
                                         std::max(0.f, speed - base) / range;
    }
    const float sign = side == 4 ? 1.f : -1.f;
    Vec3 dir = Side ? Vec3{-y * sign, x * sign, 0} : Vec3{x, y, 0};
    const Vec3 extent{2, 2, 2};
    SweepHit hit;
    if (!movement_hit(w, pawn, pos, {pos.x + reach * dir.x, pos.y + reach * dir.y, pos.z},
                      extent, 0x24ce, hit) || hit.time <= 0 || std::fabs(hit.normal.z) > .2f) return;
    const auto n = hit.normal;
    const float cross = x * n.y - y * n.x;
    const float approach = -(x * n.x + y * n.y);
    const float degrees = 65536.f / 360.f;
    if (Side) {
        if (std::fabs(cross) < UeMath::get().cos_u(int(degrees * w.get_float(move, "WallRunningStrafeStartAngle"))))
            return;
    } else {
        const auto angle = [&](const char* field) { return UeMath::get().sin_u(int(degrees * w.get_float(move, field))); };
        if (approach < angle("WallRunningForwardMinStartAngle") ||
            approach > angle("WallRunningForwardMaxStartAngle")) return;
        side = cross > 0 ? 5 : 4;
    }
    // 0x011f67b0 / 0x011f5a10 require a second contact high enough for
    // a run; a single chest-height hit would accept the tutorial rail.
    Vec3 high{pos.x, pos.y, pos.z + w.get_float(move, "WallRunningMinWallHeight") -
                                     shape.half_extent.z - extent.z};
    SweepHit upper;
    if (!movement_hit(w, pawn, high, {high.x + dir.x * reach, high.y + dir.y * reach, high.z},
                      extent, 0x24ce, upper) || upper.normal.x * n.x + upper.normal.y * n.y < .96f) return;
    Vec3 contact{hit.location.x - extent.x * n.x, hit.location.y - extent.y * n.y, pos.z};
    if (radius <= 0 || n.x * v.x + n.y * v.y >= 0) return;
    auto put = [&](const char* key, const auto& value) {
        auto* p = type->find_prop(names().make(key));
        if (!p || p->size() != int(sizeof value)) vm.fail(&f, "invalid wall hit field");
        std::memcpy(out + p->offset, &value, sizeof value);
    };
    put("MoveActor", hit.actor);
    put("MoveNormal", n);
    put("LedgeLocation", contact);
    put("LedgeNormal", upper.normal);
    for (auto* key : {"FeetExcluded", "HandsExcluded"}) {
        auto* p = type->find_prop(names().make(key));
        if (!p || p->pk != PropKind::Bool) vm.fail(&f, "invalid wall exclusion");
        bool_set(p, out + p->offset, w.get_bool(hit.actor, key[0] == 'F' ? "bExludeFootMoves" : "bExludeHandMoves"));
    }
    if (result) *result = Side ? 1 : side;
}

void check_auto_moves(World& w, Object* pawn, Object* move) {
    // The native physics-move check (0x01206f60) tests 81 and 9 on
    // ledge result 2, even for the challenge named "SpeedVault".
    if (w.get_bool(move, "bCheckForWallClimb")) {
        auto* run = move_at(w, pawn, 40);
        if (can_do_move(w, run)) {
            const auto side = w.get_byte(run, "NextMove");
            if ((side == 4 || side == 5) && set_move(w, pawn, side)) return;
        }
    }
    if (w.get_float(move, "MoveActiveTime") <= w.get_float(move, "bDelayTimeCheckAutoMoves")) return;
    auto* cylinder = component(w, pawn, "CylinderComponent");
    const auto pos = w.get_vec(pawn, "Location");
    const auto velocity = w.get_vec(pawn, "Velocity");
    const int yaw = w.get_rot(pawn, "Rotation").yaw;
    const float x = UeMath::get().cos_u(yaw), y = UeMath::get().sin_u(yaw);
    if (velocity.x * x + velocity.y * y < 0) return;
    const float width = w.get_float(move, "HandPlantExtentCheckWidth");
    const float height = w.get_float(move, "HandPlantExtentCheckHeight");
    const float distance = w.get_float(move, "HandPlantCheckDistance");
    const float z = pos.z - w.get_float(cylinder, "CollisionHeight") + w.get_float(move, "HandPlantCheckHeight");
    SweepHit wall, top;
    const Vec3 start{pos.x, pos.y, z};
    const Vec3 end{pos.x + x * distance, pos.y + y * distance, z};
    if (!movement_hit(w, pawn, start, end, {width, width, height}, 0x24ce, wall) ||
        wall.time <= 0 || std::fabs(wall.normal.z) > .2f) return;
    const float dot = -(wall.normal.x * x + wall.normal.y * y);
    if (dot <= 0) return;
    const float reach = relative_extent(width, wall.normal.x, wall.normal.y) / dot;
    const float depth = w.get_float(pawn, "LedgeFindDepth");
    Vec3 edge{wall.location.x + x * reach, wall.location.y + y * reach, z};
    Vec3 a{edge.x - wall.normal.x * depth, edge.y - wall.normal.y * depth, z + height};
    if (!movement_hit(w, pawn, a, {a.x, a.y, z - height}, {}, 0x24ce, top) || top.time <= 0) return;
    if (top.normal.z < .98f) return;
    edge.z = top.location.z;
    w.set_vec(pawn, "MoveNormal", wall.normal);
    w.set_vec(pawn, "MoveLedgeLocation", edge);
    w.set_vec(pawn, "MoveLedgeNormal", top.normal);
    w.set_object(pawn, "MovementActor", top.actor);
    w.set_bool(pawn, "bFoundLedge", true);
    w.set_byte(pawn, "MoveLedgeResult", 2);
    if (w.get_bool(move, "bCheckForVaultOver") &&
        (request_move(w, pawn, 81) || request_move(w, pawn, 9))) return;
    if (!w.get_bool(move, "bCheckForGrab")) return;
    auto* grab = move_at(w, pawn, 14);
    if (!grab) return;
    const auto offset = w.get_vec(grab, "GrabDesiredLedgeOffset");
    const float dz = edge.z - pos.z;
    if (velocity.z <= w.get_float(grab, "IntoGrabZVelocityThreshold") && dz > 0 && dz <= offset.z &&
        wall.time * distance <= w.get_float(grab, "IntoGrabMaxDistance") &&
        dot >= UeMath::get().cos_u(int(w.get_float(grab, "IntoGrabMaxAngle") * 65536.f / 360)))
        request_move(w, pawn, 14);
}

void advance_wall_run(World& w, Object* pawn, Object* move, float dt) {
    // 0x012073c0: PHYS_WallRunning (12) is not integrated by physWalking.
    if (w.get_byte(pawn, "Physics") != 12) {
        if (w.get_byte(pawn, "Physics") == PHYS_Falling) set_move(w, pawn, 2);
        return;
    }
    auto fall = [&] {
        w.event(pawn, "FallingOffWall");
        if (w.get_byte(pawn, "Physics") == 12) actor_set_physics(w, pawn, PHYS_Falling);
    };
    const auto pos = w.get_vec(pawn, "Location");
    const auto shape = actor_shape(w, pawn);
    const auto n = w.get_vec(move, "WallNormal");
    const float radius = relative_extent(shape.half_extent.x, n.x, n.y);
    const float reach = radius + w.get_float(move, "WallRunningStrafeCheckDistance");
    SweepHit contact;
    auto v = w.get_vec(pawn, "Velocity");
    if (v.z < w.get_float(move, "WallRunningVelocityStopLimit") ||
        !movement_hit(w, pawn, pos, {pos.x - reach * n.x, pos.y - reach * n.y, pos.z},
                      {}, 0x24ce, contact) || contact.normal.x * n.x + contact.normal.y * n.y < .96f) {
        fall();
        return;
    }
    const float gap = reach * contact.time - radius;
    // WallrunJump.StartMove projects velocity against PawnOwner.Floor.
    w.set_vec(pawn, "Floor", contact.normal);
    const float along = v.x * n.y - v.y * n.x;
    const float align = w.get_float(move, "WallRunningHorisontalAlignSpeed");
    const float approach = std::clamp(gap / dt, -align, align);
    const float speed = detmath::sqrt(v.x*v.x + v.y*v.y);
    const float tangent = std::copysign(detmath::sqrt(std::max(0.f, speed*speed - approach*approach)), along);
    v.x = n.y * tangent - n.x * approach;
    v.y = -n.x * tangent - n.y * approach;
    const float accel = -w.get_float(move, v.z > 0 ? "WallRunningHorisontalAcceleration" :
                                                     "WallRunningHorisontalDeceleration");
    v.z += dt * accel;
    w.set_vec(pawn, "Acceleration", {0, 0, accel});
    w.set_vec(pawn, "Velocity", v);
    const Vec3 delta{v.x * dt, v.y * dt, v.z * dt};
    const Vec3 end{pos.x + delta.x, pos.y + delta.y, pos.z + delta.z};
    SweepHit hit;
    const auto filter = blocking_volume_trace_filter(pawn);
    LineTraceQuery query{};
    query.filter = &filter;
    if (collision_world()->sweep_cylinder(pos, end, shape.half_extent.x, shape.half_extent.z,
                                          &hit, &delta, &query)) {
        w.set_vec(pawn, "Location", hit.location);
        fall();
        return;
    }
    w.set_vec(pawn, "Location", end);
    if (!w.get_bool(move, "bHasReachedWall") && std::fabs(gap) <= align * dt)
        w.event(move, "ReachedWall");
}

void align_falling(World& w, Object* pawn, Object* move, float dt) {
    if (!w.get_bool(move, "bUsePreciseLocation") || w.get_byte(move, "PreciseLocationInterpMode") != 4)
        return;
    // 0x011fd79d steers in XY, leaving gravity in charge of the descent.
    // The cylinder still goes through the normal PHYS_Falling sweep.
    const auto goal = w.get_vec(move, "PreciseLocation");
    const auto pos = w.get_vec(pawn, "Location");
    const float dx = goal.x - pos.x, dy = goal.y - pos.y, dz = goal.z - pos.z;
    const float distance = detmath::sqrt(dx*dx + dy*dy);
    const float speed = w.get_float(move, "PreciseLocationSpeed");
    auto v = w.get_vec(pawn, "Velocity");
    if (distance*distance + dz*dz <= 4.f) {
        w.set_bool(move, "bUsePreciseLocation", false);
        w.set_bool(move, "bReachedPreciseLocation", true);
        w.event(move, "ReachedPreciseLocation");
        return;
    }
    if (v.z < 0 && dz > 0) {
        w.set_bool(move, "bUsePreciseLocation", false);
        w.event(move, "FailedToReachPreciseLocation");
        return;
    }
    const float scale = distance > 0 ? std::min(speed / distance, 1.f / dt) : 0;
    v.x = dx * scale;
    v.y = dy * scale;
    if (v.z < 0 && distance < speed * dt)
        v.z = std::max(v.z, dz / dt - actor_gravity_z(w, pawn) * dt);
    w.set_vec(pawn, "Velocity", v);
    w.set_vec(pawn, "Acceleration", {});
}

void advance_vault(World& w, Object* pawn, Object* move, float dt) {
    // physWalking/physFalling deliberately skip PHYS_Flying. The vault
    // script disables collision only after its onto/over/floor traces pass.
    if (w.get_byte(pawn, "Physics") != 4 || !w.get_bool(move, "bDisableCollision") ||
        !w.get_bool(move, "bUsePreciseLocation") || w.get_bool(move, "bReachedPreciseLocation")) return;
    const auto mode = w.get_byte(move, "PreciseLocationInterpMode");
    if (mode != 0 && mode != 2) return;
    const auto pos = w.get_vec(pawn, "Location");
    const auto goal = w.get_vec(move, "PreciseLocation");
    const Vec3 delta{goal.x - pos.x, goal.y - pos.y, goal.z - pos.z};
    const auto v = me_vault_velocity(delta, w.get_float(move, "PreciseLocationSpeed"),
                                     w.get_vec(pawn, "Velocity").z, actor_gravity_z(w, pawn), dt, mode == 2);
    w.set_vec(pawn, "Velocity", v);
    const Vec3 next{pos.x + v.x * dt, pos.y + v.y * dt, pos.z + v.z * dt};
    w.set_vec(pawn, "Location", next);
    if (std::fabs(goal.x - next.x) < .01f && std::fabs(goal.y - next.y) < .01f &&
        std::fabs(goal.z - next.z) < .01f) {
        w.set_bool(move, "bReachedPreciseLocation", true);
        w.set_bool(move, "bUsePreciseLocation", false);
        w.event(move, "ReachedPreciseLocation");
    }
}

void tick_move(World& w, Object* pawn, float dt) {
    if (!pawn || !(dt > 0)) return;
    auto* move = active_move(w, pawn);
    if (!move) return;
    sample_speed(w, pawn, dt);
    // TdMove 0x011f2cf0 dispatches the script timer before advancing age.
    const float timer = w.get_float(move, "Timer");
    if (timer > 0.f) {
        w.set_float(move, "Timer", std::max(0.f, timer - dt));
        if (timer <= dt) w.event(move, "OnTimer");
    }
    w.set_float(move, "MoveActiveTime", w.get_float(move, "MoveActiveTime") + dt);
    if (move == active_move(w, pawn) && w.get_byte(pawn, "Physics") == PHYS_Falling) {
        // TdPhysicsMove 0x01206e92: this gate is a signed Z velocity, not
        // a time since launch. The transition itself stays in TdPawn.SetMove.
        if (w.get_bool(move, "bCheckExitToFalling") &&
            w.get_vec(pawn, "Velocity").z < w.get_float(move, "ExitToFallingZSpeed"))
            set_move(w, pawn, 2);
        else if (w.get_byte(pawn, "MovementState") == 11)
            check_auto_moves(w, pawn, move);
    }
    const auto state = w.get_byte(pawn, "MovementState");
    if ((state == 14 || state == 8 || state == 9) && w.get_byte(pawn, "Physics") == PHYS_Falling)
        align_falling(w, pawn, active_move(w, pawn), dt);
    if (state == 8 || state == 9) advance_vault(w, pawn, active_move(w, pawn), dt);
    if (state == 4 || state == 5) advance_wall_run(w, pawn, active_move(w, pawn), dt);
    // The shared walking integrator brakes by (1 - friction * dt) with
    // zero acceleration. Apply the slide's factor without changing the
    // shared PhysicsVolume, so other actors keep their own friction.
    if (move == active_move(w, pawn) && w.get_byte(pawn, "MovementState") == 16 &&
        w.get_byte(pawn, "Physics") == PHYS_Walking) {
        const auto a = w.get_vec(pawn, "Acceleration");
        auto* volume = w.get_object(pawn, "PhysicsVolume");
        const float drag = dt * (volume ? w.get_float(volume, "GroundFriction") : kDefaultGroundFriction);
        if (a.x == 0 && a.y == 0 && drag > 0 && drag < 1) {
            auto v = w.get_vec(pawn, "Velocity");
            const float scale = (1 - drag * w.get_float(move, "FrictionModifier")) / (1 - drag);
            w.set_vec(pawn, "Velocity", {v.x * scale, v.y * scale, v.z});
        }
    }
    if (move != active_move(w, pawn) || !w.get_bool(move, "bUsePreciseRotation") ||
        w.get_bool(move, "bReachedPreciseRotation")) return;

    // 0x011fdaa0: shorten to the signed 16-bit arc, truncate each step
    // towards zero and snap on the last frame. Rotation only, not pitch.
    const float left = w.get_float(move, "PreciseRotationInterpolationTime");
    const int target = w.get_rot(move, "PreciseRotation").yaw;
    auto rot = w.get_rot(pawn, "Rotation");
    const bool done = left <= dt;
    const int step = done ? 0 : int(signed_yaw(target - rot.yaw) * (dt / left));
    rot.yaw = done ? target : signed_yaw(rot.yaw + step);
    w.set_rot(pawn, "Rotation", rot);
    w.set_rot(pawn, "DesiredRotation", rot);
    auto* pc = w.get_object(pawn, "Controller");
    if (pc && !w.get_bool(move, "bDisableControllerFacingPawnYawRotation")) {
        auto view = w.get_rot(pc, "Rotation");
        view.yaw = done ? target : signed_yaw(view.yaw + step);
        w.set_rot(pc, "Rotation", view);
    }
    if (!done) {
        w.set_float(move, "PreciseRotationInterpolationTime", left - dt);
        return;
    }
    w.set_bool(move, "bUsePreciseRotation", false);
    if (w.get_bool(move, "bUsePreciseLocation"))
        w.set_bool(move, "bDelayRotationAndLocationCallback", true);
    w.event(move, "ReachedPreciseRotation");
}

// PC 0x012050f0 -> 0x011f4160. Sweep the tall search box, then probe
// down behind the wall. The returned XY is on the lip, not the inset ray.
void find_ledge_in_front(Vm& vm, Frame& f, Object* move, uint8_t* result) {
    Vec3 temp[3]{};
    auto* location = vm.get_ref(f, reinterpret_cast<uint8_t*>(&temp[0]));
    auto* ledge_normal = vm.get_ref(f, reinterpret_cast<uint8_t*>(&temp[1]));
    auto* move_normal = vm.get_ref(f, reinterpret_cast<uint8_t*>(&temp[2]));
    vm.finish(f);
    auto& w = *vm.world;
    auto* pawn = w.get_object(move, "PawnOwner");
    if (!pawn || !collision_world()) vm.fail(&f, "ledge search needs pawn and collision");
    auto start = w.get_vec(pawn, "Location");
    const auto extent = w.get_vec(pawn, "LedgeFindExtent");
    const float distance = w.get_float(pawn, "LedgeFindDistance");
    const float depth = w.get_float(pawn, "LedgeFindDepth");
    const auto yaw = w.get_rot(pawn, "Rotation").yaw;
    const float x = UeMath::get().cos_u(yaw), y = UeMath::get().sin_u(yaw);
    const Vec3 end{start.x + distance * x, start.y + distance * y, start.z};
    SweepHit wall, top;
    uint32_t found = 0;
    if (movement_hit(w, pawn, start, end, extent, 0x24ce, wall) && wall.time > 0.f) {
        auto n = wall.normal;
        const float len = detmath::sqrt(n.x * n.x + n.y * n.y);
        if (len > 0.f) {
            n = {n.x / len, n.y / len, 0};
            const float dot = std::fabs(x * n.x + y * n.y);
            const float reach = relative_extent(extent.x, n.x, n.y) / (dot > 0.f ? dot : 1.f);
            Vec3 edge{wall.location.x + x * reach, wall.location.y + y * reach, wall.location.z};
            Vec3 above{edge.x - n.x * depth, edge.y - n.y * depth, edge.z + extent.z};
            Vec3 below{above.x, above.y, edge.z - extent.z};
            if (movement_hit(w, pawn, above, below, {}, 0x24ce, top) && top.time > 0.f) {
                edge.z = top.location.z;
                std::memcpy(location, &edge, sizeof edge);
                std::memcpy(ledge_normal, &top.normal, sizeof top.normal);
                std::memcpy(move_normal, &wall.normal, sizeof wall.normal);
                w.set_object(pawn, "MovementActor", top.actor);
                found = 1;
            }
        }
    }
    if (result) std::memcpy(result, &found, sizeof found);
}
}  // namespace

Vec3 me_vault_velocity(Vec3 d, float speed, float vertical, float gravity, float dt, bool arc) {
    if (!(dt > 0 && speed > 0)) return {};
    // 0x011fcee3 caps full 3D speed; 0x011fd24c instead caps XY and
    // solves for vertical acceleration over the remaining horizontal time.
    const float distance = detmath::sqrt(d.x * d.x + d.y * d.y + (arc ? 0.f : d.z * d.z));
    const float time = std::max(dt, distance / speed);
    Vec3 v{d.x / time, d.y / time, d.z / time};
    if (arc && time > dt) {
        if (d.z >= 0)
            v.z = std::min(d.z / dt, 2.f * d.z / time);
        else {
            const float acceleration = 2.f * (d.z - vertical * time) / (time * time);
            v.z = std::max(d.z / dt, vertical + std::min(acceleration, gravity) * dt);
        }
    }
    return v;
}

MeParkourInput::MeParkourInput(Linker& linker) {
    auto* type = linker.find_class("Engine.AnimSequence");
    if (!type) throw std::runtime_error("missing AnimSequence");
    const auto standing = names().make("StandTurn180Right");
    const auto running = names().make("RunTurn180");
    auto* p = type->find_prop(names().make("SequenceName"));
    if (!p || p->pk != PropKind::Name) throw std::runtime_error("missing SequenceName");
    for (auto* o : linker.objects()) {
        if (!o || !o->props || !o->is_a(type)) continue;
        Name name;
        std::memcpy(&name, o->props + p->offset, sizeof name);
        if (name != standing && name != running) continue;
        AnimSequence seq;
        std::string why;
        if (!load_anim_sequence(o, &seq, &why) || seq.tracks.empty() || seq.tracks[0].rot.empty())
            throw std::runtime_error("cannot read turn root: " + why);
        turns_.emplace(o, Turn{std::move(seq.tracks[0]), seq.length});
    }
}

void MeParkourInput::apply_root_turn(World& w, Object* pawn) {
    if (!w.get_bool(pawn, "bIsUsingRootRotation") || w.get_byte(pawn, "MovementState") != 24) {
        turn_node_ = nullptr;
        last_yaw_ = 0;
        return;
    }
    auto* move = active_move(w, pawn);
    auto* node = w.get_object(move, "CurrentCustomAnimNode");
    if (!node) return;
    auto* tree = animtree_runtime_for_object(w, node);
    auto* clip = tree ? tree->find_sequence(w.get_name(node, "AnimSeqName")) : nullptr;
    const auto it = turns_.find(clip);
    if (it == turns_.end()) throw std::runtime_error("no retained turn track");
    const auto& turn = it->second;
    Vec3 pos{};
    Quat q{};
    sample_track(turn.root, w.get_float(node, "CurrentTime"), turn.length, false, &pos, &q);
    // Both PC turn clips use the authored root's Y axis. Integrate the
    // sampled delta only while UseRootRotation is enabled by the script.
    const int yaw = ue_round(detmath::atan2(q.y, q.w) * (65536.f / 3.1415926535897932f));
    const int delta = signed_yaw(yaw - (node == turn_node_ ? last_yaw_ : 0));
    for (auto* actor : {pawn, w.get_object(pawn, "Controller")}) {
        if (!actor) continue;
        auto r = w.get_rot(actor, "Rotation");
        r.yaw = signed_yaw(r.yaw + delta);
        w.set_rot(actor, "Rotation", r);
    }
    turn_node_ = node;
    last_yaw_ = yaw;
}

void MeParkourInput::update(uint32_t buttons, const std::function<void(const char*)>& send) {
    const uint32_t released = held_ & ~buttons;
    const uint32_t pressed = buttons & ~held_;
    held_ = buttons;
    for (const auto& b : bindings)
        if (b.release && (released & b.button)) send(b.release);
    for (const auto& b : bindings)
        if (b.press && (pressed & b.button)) send(b.press);
}

bool MeParkourInput::tick(MeWorld& session, const PadSample& sample) {
    auto& w = session.world;
    auto* player = w.local_player();
    if (!player || !player->player_input()) throw std::logic_error("no active ME player");
    auto* pawn = w.get_object(player->controller(), "Pawn");
    const uint8_t physics = w.get_byte(pawn, "Physics");
    const auto origin = w.get_vec(pawn, "Location");
    const bool gameplay = w.tick(sample.dt, [&](bool active, float& dt) {
        player->begin_frame();
        if (active) {
            player->set_axis("aBaseY", pad_binding_axis(sample.ly, true, .3f));
            player->set_axis("aStrafe", pad_binding_axis(sample.lx, false, .3f));
            player->set_axis("aTurn", pad_binding_axis(sample.rx, false, .3f));
            player->set_axis("aLookUp", pad_binding_axis(sample.ry, false, .3f));
            if (sample.buttons & MeL1) player->set_axis("aUp", 100.f * dt);
        }
        update(active ? sample.buttons : sample.buttons & MeStart, [&](const char* command) {
            if (!player_script_exec(w, player->controller(), command))
                throw std::runtime_error(std::string("unhandled ME input: ") + command);
        });
        if (active) tick_move(w, w.get_object(player->controller(), "Pawn"), dt);
        return true;
    });
    if (gameplay && pawn && w.is_live(pawn)) {
        // TdPawn::SetPhysics (0x012b0d13) records Z on entry, not the
        // trajectory apex. Landed/CanSkillRoll compare it with the floor.
        if (physics != PHYS_Falling && w.get_byte(pawn, "Physics") == PHYS_Falling)
            w.set_float(pawn, "EnterFallingHeight", origin.z);
        apply_root_turn(w, pawn);
    }
    audio_tick(sample.dt, !gameplay);
    return gameplay;
}

void register_me_parkour_natives(World& world, Vm& vm) {
    if (vm.world != &world) throw std::logic_error("ME parkour needs the prepared world");
    // Landing spawns a pooled dust emitter. The HUD also writes streak
    // parameters while running. Use the existing engine lifecycle for both.
    if (!world.particle_life()) world.enable_particle_life({});
    register_particle_natives(vm, world);
    const struct { const char* path; NativeFn fn; } entries[] = {
        {"TdGame.TdMove_Jump.IsOkToJump", is_ok_to_jump},
        {"TdGame.TdMove.FindLedgeInFrontOfPlayer", find_ledge_in_front},
        {"TdGame.TdMove.MovementTrace", movement_trace},
        {"TdGame.TdMove.CalculateRelativeExtent", calculate_relative_extent},
        {"TdGame.TdMove.GetMovementExclusionVolume", exclusion_volume},
        {"TdGame.TdMove_WallRun.FindWallForward", find_wall<false>},
        {"TdGame.TdMove_WallRun.FindWallSide", find_wall<true>},
        {"TdGame.TdMove_Grab.CheckWallLegPlacement", check_legs},
        {"TdGame.TdMove_Grab.IsHangingFree", hanging_free},
        {"TdGame.TdAnimNodeBlendList.SetActiveMove", set_active_move},
        {"TdGame.TdMove_Landing.IsLandingOnSoftObject", landing_surface},
        {"TdGame.TdPawn.SetTargetMeshZ", set_target_mesh_z},
        {"TdGame.TdPawn.OffsetMeshXY", offset_mesh_xy},
        {"TdGame.TdPawn.GetAverageSpeed", average_speed},
        {"TdGame.TdPawn.PlayCustomAnim", play_custom_anim},
        {"TdGame.TdPawn.GetCustomAnimation", get_custom_animation},
        {"Engine.Actor.PlaySound", play_sound},
        {"Engine.Actor.Move", move_actor},
        {"Engine.Actor.IsOverlapping", is_overlapping},
    };
    for (const auto& e : entries)
        if (!vm.register_native(e.path, e.fn))
            throw std::runtime_error(std::string("missing ME declaration: ") + e.path);
}
}  // namespace amr
