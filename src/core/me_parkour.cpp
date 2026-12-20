#include "me_parkour.h"
#include "me_sp01.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <string>

#include "actor_collision.h"
#include "animtree.h"
#include "audio_runtime.h"
#include "me_trace.h"
#include "me_training.h"
#include "me_zipline.h"
#include "me_world.h"
#include "movement.h"
#include "natives_engine.h"
#include "particle_life.h"
#include "particle_source.h"
#include "props.h"
#include "ue_math.h"

namespace amr {
float me_closest_spline_point(const Vec3* points, int count, Vec3 pos, Vec3& closest, int hint) {
    if (!points || count < 1) {
        closest = {};
        return -1;
    }
    const int first = std::clamp(hint, 0, std::max(0, count - 2));
    float param = float(first), best = -1;
    Vec3 nearest = points[first];
    for (int i = first; i + 1 < count; ++i) {
        const auto a = points[i], b = points[i+1];
        const float x = b.x - a.x, y = b.y - a.y, z = b.z - a.z;
        const float len2 = x*x + y*y + z*z;
        if (len2 <= 0) continue;
        const float dot = (pos.x - a.x)*x + (pos.y - a.y)*y + (pos.z - a.z)*z;
        const float t = std::clamp(dot / len2, 0.f, 1.f);
        const Vec3 p{a.x + t*x, a.y + t*y, a.z + t*z};
        const float dx = pos.x-p.x, dy = pos.y-p.y, dz = pos.z-p.z;
        const float d2 = dx*dx + dy*dy + dz*dz;
        if (best < 0 || d2 < best) {
            best = d2;
            nearest = p;
            param = float(i) + t;
        }
    }
    closest = nearest;
    return param;
}

namespace {
constexpr uint8_t PHYS_Flying = 4;
constexpr uint8_t PHYS_WallRunning = 12;
constexpr uint8_t PHYS_WallClimbing = 13;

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
    // DefaultInput.ini also names ReleasedSwitchWeapon, but v536 exports
    // only the press. Dispatching the stale release aborts the next tick.
    {MeTriangle, "PressedSwitchWeapon", nullptr},
    {MeCircle, "LookAtPress", "LookAtRelease"},
    {MeStart, nullptr, "PauseGame"},
};

// TestHit builds TraceHitInfo from the target's third-person mesh. A
// skeletal body can have a different material from its neighbours.
void bone_material(Vm& vm, Frame& f, Object* mesh, uint8_t* result) {
    const auto bone = vm.get_name(f);
    vm.finish(f);
    auto& w = *vm.world;
    Object* material = w.get_object(mesh, "PhysMaterialOverride");
    auto* asset = w.get_object(mesh, "PhysicsAsset");
    auto* p = asset ? w.prop_of(asset, "BodySetup") : nullptr;
    auto* inner = p && p->pk == PropKind::Array ? prop_inner(p) : nullptr;
    if (!material && asset && asset->props && inner && inner->pk == PropKind::Object &&
        prop_element_stride(inner) == sizeof(Object*)) {
        ScriptArray bodies;
        std::memcpy(&bodies, asset->props + p->offset, sizeof bodies);
        for (int i = 0; bodies.data && i < bodies.num; ++i) {
            auto* body = static_cast<Object**>(bodies.data)[i];
            if (body && w.get_name(body, "BoneName") == bone) {
                material = w.get_object(body, "PhysMaterial");
                break;
            }
        }
    }
    if (result) put_object(result, material);
}

// TdMove_Barge::FindAdditionalTargets (PC 0x011fa370). CalcBargeDamage
// already accepted the centre ray. Only then does the wider sweep append
// other interactable actors, leaving damage and its timing to the move.
void barge_targets(Vm& vm, Frame& f, Object* move, uint8_t*) {
    Vec3 start{}, end{};
    vm.get_struct(f, &start, sizeof start);
    vm.get_struct(f, &end, sizeof end);
    auto* ignore = vm.get_object(f);
    Property* list = nullptr;
    auto* out = vm.get_ref(f, nullptr, &list);
    vm.finish(f);
    auto& w = *vm.world;
    auto* pawn = w.get_object(move, "PawnOwner");
    auto* inner = list && list->pk == PropKind::Array ? prop_inner(list) : nullptr;
    auto* info = inner && inner->pk == PropKind::Struct ? prop_struct_type(inner) : nullptr;
    auto* actor = info ? info->find_prop(names().make("BargeActor")) : nullptr;
    auto* normal = info ? info->find_prop(names().make("HitNormal")) : nullptr;
    auto* location = info ? info->find_prop(names().make("HitLocation")) : nullptr;
    if (!pawn || !collision_world() || !out || !actor || actor->pk != PropKind::Object ||
        !normal || normal->pk != PropKind::Struct || normal->size() != sizeof(Vec3) ||
        !location || location->pk != PropKind::Struct || location->size() != sizeof(Vec3))
        vm.fail(&f, "invalid FindAdditionalTargets context or BargeHitInfo");

    constexpr Vec3 extent{20.f, 20.f, 20.f};
    ActorLineTrace policy{pawn, ActorTraceTargets::All};
    policy.flags = 0x209f;
    auto hits = actor_trace_hits(w, pawn, start, end, extent, false, &policy);
    auto query = policy.geometry_query(&hits);
    const auto filter = blocking_volume_trace_filter(pawn, policy.flags);
    query.filter = &filter;
    SweepHit nearest;
    collision_world()->line_trace(start, end, extent, &nearest, nullptr, -2.f, false,
                                  SweepContact::Any, &query);
    std::stable_sort(hits.begin(), hits.end(),
                     [](const auto& a, const auto& b) { return a.time < b.time; });
    const int stride = prop_element_stride(inner);
    ScriptArray targets;
    std::memcpy(&targets, out, sizeof targets);
    for (const auto& hit : hits) {
        if (!hit.actor || hit.actor == ignore || !w.get_bool(hit.actor, "bInteractable")) continue;
        const int index = targets.num;
        array_resize(targets, index + 1, stride);
        if (targets.num != index + 1) vm.fail(&f, "BargeHitInfo allocation failed");
        std::memcpy(out, &targets, sizeof targets);
        auto* row = static_cast<uint8_t*>(targets.data) + size_t(index) * stride;
        const float xy = hit.normal.x * hit.normal.x + hit.normal.y * hit.normal.y;
        const float scale = xy < 1.e-8f ? 0.f : 1.f / detmath::sqrt(xy);
        const Vec3 direction{hit.normal.x * scale, hit.normal.y * scale, 0.f};
        std::memcpy(row + actor->offset, &hit.actor, sizeof hit.actor);
        std::memcpy(row + normal->offset, &direction, sizeof direction);
        std::memcpy(row + location->offset, &hit.location, sizeof hit.location);
    }
}

void is_ok_to_jump(Vm& vm, Frame& f, Object*, uint8_t* result) {
    vm.finish(f);
    // 0x011ac0f0 calls 0x011f3620, which returns zero. In StartMove
    // this gates NotifyJump, not CanDoMove or the launch impulse.
    const uint32_t value = 0;
    if (result) std::memcpy(result, &value, sizeof value);
}

void display_hit(Vm& vm, Frame& f, Object*, uint8_t*) {
    // Retail TdGame.TdHudEffectManager.DisplayHit(vector HitDir, int Damage, byte DamageType).
    Vec3 hit_dir{};
    vm.get_struct(f, &hit_dir, sizeof hit_dir);
    const int32_t damage = vm.get_int(f);
    const uint8_t damage_type = vm.get_byte(f);
    vm.finish(f);
    (void)hit_dir;
    (void)damage;
    (void)damage_type;
    // Record the hit impulse timestamp for live HUD blood-vignette telemetry.
    if (vm.me_state && vm.world) vm.me_state->hit_flash_time = vm.world->time();
}

void activate_charged(Vm& vm, Frame& f, Object* effect, uint8_t*) {
    vm.finish(f);
    auto& w = *vm.world;
    // TdHudEffect_ReactionTime 0x012613c0 copies the charged PP envelope.
    auto* settings = w.prop_of(effect, "PPStrengthCharged");
    auto* type = settings && settings->pk == PropKind::Struct ? prop_struct_type(settings) : nullptr;
    auto duration = [&](const char* name) {
        auto* p = type ? type->find_prop(names().make(name)) : nullptr;
        if (!p || p->pk != PropKind::Float) vm.fail(&f, "invalid charged PP settings");
        float value;
        std::memcpy(&value, effect->props + settings->offset + p->offset, sizeof value);
        return value;
    };
    w.set_float(effect, "PPFadeInTimerCharged", duration("FadeInDuration"));
    w.set_float(effect, "PPPeakDurationTimerCharged", duration("Duration"));
    w.set_float(effect, "PPFadeOutTimerCharged", duration("FadeOutDuration"));
    w.set_float(effect, "PPTargetStrengthCharged", 1.f);
    w.set_float(effect, "PPCurrentStrengthCharged", 0.f);
    if (auto* pp = w.get_object(effect, "Effect")) w.set_bool(pp, "bShowInGame", true);
    w.set_bool(effect, "bIsActive", true);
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
    me_offset_mesh_xy(*vm.world, pawn, offset, world_space);
}
}  // namespace

void me_offset_mesh_xy(World& w, Object* pawn, Vec3 offset, bool world_space) {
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

namespace {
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

void set_slot_blend_out_time(Vm& vm, Frame& f, Object* node, uint8_t*) {
    const float seconds = vm.get_float(f);
    vm.finish(f);
    vm.world->set_float(node, "PendingBlendOutTime", seconds);
}

void set_custom_anims_blend_out_time(Vm& vm, Frame& f, Object* pawn, uint8_t*) {
    const auto type = vm.get_byte(f);
    const float seconds = vm.get_float(f);
    vm.finish(f);
    if (type >= std::size(slots)) return;
    auto& w = *vm.world;
    for (auto* key : {slots[type].first, slots[type].third})
        if (auto* node = key ? w.get_object(pawn, key) : nullptr)
            w.set_float(node, "PendingBlendOutTime", seconds);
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
        // TdMove_Climb reuses an ascent clip in reverse for a downward
        // step. Starting at zero would immediately end the sequence.
        const float start = rate < 0.f && w.get_byte(pawn, "MovementState") == 21
                                ? w.get_float(rt->find_sequence(name), "SequenceLength") : 0.f;
        // 0x012baa50 sets root options only after successful slot playback.
        if (!rt->play_custom_anim(node, name, rate, in, out, loop, override_anim, start)) return;
        auto* seq = rt->custom_sequence(node);
        if (!seq) vm.fail(&f, "missing custom animation sequence");
        // SwingStrafe uses the same clip in reverse along the other side.
        if (rate < 0 && name == names().make("SwingStrafe") && w.get_float(seq, "CurrentTime") == 0.f)
            rt->set_position(seq, rt->playback_length(seq) * -rate, false);
        const auto options = [&](const char* field, uint8_t option) {
            auto* p = w.prop_of(seq, field);
            if (p && p->pk == PropKind::Byte && p->size() == 3)
                std::memset(seq->props + p->offset, option, 3);
        };
        const bool active = component(w, pawn, "Mesh") == component(w, pawn, mesh);
        options("RootBoneOption", motion && active ? 2 : 0);
        options("RootRotationOption", rotation ? 2 : 1);
        const auto state = w.get_byte(pawn, "MovementState");
        if (motion && active && (state == 21 || state == 29))
            w.set_bool(seq, "bCauseActorCeaseRelevant", true);
        w.set_bool(seq, "bCauseActorAnimEnd", true);
        w.set_bool(node, "bIsPlayingCustomAnim", true);
    };
    play(slots[type].first, "Mesh1p");
    play(slots[type].third, "Mesh3p");
}

float relative_extent(float base, float x, float y);
using me_trace::movement_hit;

// Exact MirrorsEdge.exe SSE normalization helpers (011F4836 / 011F58EC).
Vec3 pc_safe_normal(Vec3 v, bool zyx_order) {
    const float q = zyx_order ? ((v.z * v.z + v.y * v.y) + v.x * v.x)
                              : ((v.x * v.x + v.y * v.y) + v.z * v.z);
    if (q == 1.f) return v;
    if (1.e-8f > q) return {};
    const float s = 1.f / detmath::sqrt(q);
    return {v.x * s, v.y * s, v.z * s};
}

Vec3 pc_flat_normal(Vec3 v) {
    const float q = v.y * v.y + v.x * v.x;
    if (q == 1.f) return v.z == 0.f ? v : Vec3{v.x, v.y, 0.f};
    if (1.e-8f > q) return {};
    const float s = 1.f / detmath::sqrt(q);
    return {v.x * s, v.y * s, 0.f};
}

// Local UTdMove::MovementTrace helper (PC 0x011f3f40): saves and enables
// PawnOwner.bCollideWorld, leaves non-Actor/non-Time fields untouched on miss.
bool pc_local_trace(World& w, Object* pawn, SweepHit& hit, Vec3 end, Vec3 start,
                    Vec3 extent, uint32_t flags) {
    const bool prev_collide_world = w.get_bool(pawn, "bCollideWorld");
    w.set_bool(pawn, "bCollideWorld", true);
    SweepHit tmp{};
    const bool found = movement_hit(w, pawn, start, end, extent, flags, tmp);
    w.set_bool(pawn, "bCollideWorld", prev_collide_world);
    if (found) {
        hit = tmp;
        return true;
    }
    hit.time = 1.f;
    hit.actor = nullptr;
    return false;
}

Object* cylinder_of(World& w, Object* owner) {
    if (!owner) return nullptr;
    if (auto* c = component(w, owner, "CylinderComponent")) return c;
    return w.get_object(owner, "CylinderComponent");
}

// UTdMove::TestCanUnCrouch (PC 0x011fa8d0): sweeps the TdPawn CDO cylinder
// upward from PawnOwner.Location by (H * 2 - 122) via MovementTraceForBlocking.
bool test_can_uncrouch_impl(World& w, Object* move) {
    auto* pawn = w.get_object(move, "PawnOwner");
    if (!pawn || !collision_world()) return false;
    const Vec3 start = w.get_vec(pawn, "Location");
    auto* td_pawn_cls = w.linker().find_class("TdGame.TdPawn");
    Object* cdo = td_pawn_cls ? td_pawn_cls->cdo : nullptr;
    auto* cyl = cylinder_of(w, cdo);
    if (!cyl) return false;
    const float h = w.get_float(cyl, "CollisionHeight");
    const float r = w.get_float(cyl, "CollisionRadius");
    const Vec3 end{start.x, start.y, (h * 2.f - 122.f) + start.z};
    return !me_movement_trace_for_blocking(w, move, pawn, end, start, {r, r, h}, nullptr, false);
}

void test_can_uncrouch(Vm& vm, Frame& f, Object* move, uint8_t* result) {
    vm.finish(f);
    auto& w = *vm.world;
    auto* pawn = w.get_object(move, "PawnOwner");
    if (!pawn || !collision_world()) vm.fail(&f, "TestCanUnCrouch requires a pawn and level collision");
    const uint32_t ok = test_can_uncrouch_impl(w, move) ? 1u : 0u;
    if (result) std::memcpy(result, &ok, sizeof ok);
}

// UTdMove::GetLastMovementTraceInfoStatic (PC 0x011ab900 -> 0x011f2d80).
// Reads the persistent per-session last trace actor (0x01f75ce4) and actor
// exclusion flags only (no component bDeny* bits).
void get_last_movement_trace_info_static(Vm& vm, Frame& f, Object*, uint8_t*) {
    Object* tmp_actor = nullptr;
    int32_t tmp_hands = 0, tmp_feet = 0;
    auto* out_actor = vm.get_ref(f, reinterpret_cast<uint8_t*>(&tmp_actor));
    auto* out_hands = vm.get_ref(f, reinterpret_cast<uint8_t*>(&tmp_hands));
    auto* out_feet = vm.get_ref(f, reinterpret_cast<uint8_t*>(&tmp_feet));
    vm.finish(f);
    auto& w = *vm.world;
    Object* actor = vm.me_state ? vm.me_state->last_movement_trace_actor : nullptr;
    const int32_t hands = (actor && w.get_bool(actor, "bExludeHandMoves")) ? 1 : 0;
    const int32_t feet = (actor && w.get_bool(actor, "bExludeFootMoves")) ? 1 : 0;
    std::memcpy(out_actor, &actor, sizeof actor);
    std::memcpy(out_hands, &hands, sizeof hands);
    std::memcpy(out_feet, &feet, sizeof feet);
}

// UTdMove_Slide::FloorDeclineTooSteep (PC 0x011abc10 -> 0x011f30a0).
// Exact x87 binary64 comparison ((Floor.y + Floor.x)*0.0 - Floor.z*1.0) > -0.72.
void floor_decline_too_steep(Vm& vm, Frame& f, Object* move, uint8_t* result) {
    vm.finish(f);
    auto& w = *vm.world;
    auto* pawn = w.get_object(move, "PawnOwner");
    if (!pawn) vm.fail(&f, "FloorDeclineTooSteep requires PawnOwner");
    const Vec3 floor = w.get_vec(pawn, "Floor");
    volatile double xy = (double(floor.y) + double(floor.x)) * 0.0;
    const double lhs = xy - double(floor.z) * 1.0;
    const uint32_t steep = (lhs > -0.72) ? 1u : 0u;
    if (result) std::memcpy(result, &steep, sizeof steep);
}

// UTdMove_WallClimb::CheckDoubleJump (PC 0x011ac3e0 -> 0x011f5820).
void check_double_jump(Vm& vm, Frame& f, Object* move, uint8_t*) {
    vm.finish(f);
    auto& w = *vm.world;
    if (w.get_bool(move, "bPerformedDoubleJump")) return;
    if (!w.get_bool(move, "bFoundPossibleHandPlant")) return;
    auto* pawn = w.get_object(move, "PawnOwner");
    if (!pawn) return;
    Vec3 vel = w.get_vec(pawn, "Velocity");
    if (!(w.get_float(move, "MinUpwardsVelocityToDoubleJump") > vel.z)) return;
    const Vec3 dest = w.get_vec(move, "PossibleEdgeDestination");
    if (!(480.f > (dest.z - w.get_float(move, "GroundZLoc")))) return;
    auto* cyl = cylinder_of(w, pawn);
    const float h = cyl ? w.get_float(cyl, "CollisionHeight") : 0.f;
    const float a = ((dest.z - (h + w.get_vec(pawn, "Location").z)) + 4.f) *
                    w.get_float(move, "WallClimbingGravity") * 4.f;
    const float clamped = (a >= 0.01f) ? a : 0.01f;
    vel.z = float(std::sqrt(double(clamped)));
    w.set_vec(pawn, "Velocity", vel);
    w.set_vec(pawn, "Acceleration", pc_safe_normal(vel, /*zyx_order=*/false));
    w.set_bool(move, "bPerformedDoubleJump", true);
    w.event(move, "PerformDoubleJump");
}

void trace_between_actors(Vm& vm, Frame& f, Object* move, uint8_t* result) {
    Vec3 end{}, start{};
    vm.get_struct(f, &end, sizeof end);
    vm.get_struct(f, &start, sizeof start);
    vm.finish(f);
    auto& w = *vm.world;
    auto* pawn = w.get_object(move, "PawnOwner");
    if (!pawn || !collision_world()) vm.fail(&f, "disarm trace needs pawn and collision");
    // Disarm.CanDoMove traces to the other pawn's centre. Its own
    // cylinder is the destination, not an obstruction along the way.
    SweepHit hit{};
    const bool blocked = movement_hit(w, pawn, start, end, {}, 0x24ce, hit) &&
                         (!hit.actor || hit.actor != w.get_object(move, "DisarmedPawn"));
    if (vm.me_state) vm.me_state->last_movement_trace_actor = blocked ? hit.actor : nullptr;
    if (result) put_bool(result, blocked);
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
    SweepHit hit{};
    // 0x011f9760 uses 0x22ce + 0x200 when FindClosest is supplied and true.
    const auto flags = closest ? 0x24ce : 0x22ce;
    uint32_t found = movement_hit(w, pawn, start, end, extent, flags, hit);
    // At 30 Hz the first wall contact can already overlap the side of
    // the cylinder. Wall runs and push-offs need vertical clearance
    // from the aligned wall distance, or they see zero headroom.
    const auto state = w.get_byte(pawn, "MovementState");
    if (found && end.z > start.z && start.x == end.x && start.y == end.y &&
        extent.x > 0 && extent.z > 1.f && (state == 4 || state == 5 || state == 12)) {
        // At the seam of a slanted panel, a box overlapping the wall
        // can hit a triangle edge a little later with a downward normal.
        // Confirm the same wall at the pawn centre before projecting the
        // test out of it. The second full sweep still checks headroom.
        const bool side = hit.time == 0 && std::fabs(hit.normal.z) < .1f;
        const auto n = side ? hit.normal : w.get_vec(move, "WallNormal");
        const float reach = 2 * extent.x;
        SweepHit wall;
        if ((side || n.x * n.x + n.y * n.y > .96f) &&
            movement_hit(w, pawn, start, {start.x - n.x * reach, start.y - n.y * reach, start.z},
                         {}, flags, wall) &&
            (side || (wall.actor && wall.actor == hit.actor && std::fabs(wall.normal.z) < .1f &&
                      n.x * wall.normal.x + n.y * wall.normal.y > .96f))) {
            // A slanted wall may lean into the entire height of the
            // swept box even when the centre trace hits a vertical panel.
            const float height = 2.f * extent.z + (end.z - start.z);
            const float radius = relative_extent(extent.x, n.x, n.y) + std::fabs(n.z) * height;
            const float adjustment = std::max(0.f, radius + 2.f - reach * wall.time);
            if (adjustment > 0.f) {
                start.x = end.x = start.x + n.x * adjustment;
                start.y = end.y = start.y + n.y * adjustment;
                found = movement_hit(w, pawn, start, end, extent, flags, hit);
            }
        }
    }
    if (vm.me_state) vm.me_state->last_movement_trace_actor = found ? hit.actor : nullptr;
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

void check_valid_floor(Vm& vm, Frame& f, Object* pawn, uint8_t* result) {
    Vec3 direction{}, normal{};
    vm.get_struct(f, &direction, sizeof direction);
    vm.get_struct(f, &normal, sizeof normal);
    const bool slide = vm.get_bool(f);
    vm.finish(f);
    const uint32_t valid = me_check_valid_floor(*vm.world, pawn, direction, normal, slide);
    if (result) std::memcpy(result, &valid, sizeof valid);
}

bool is_soft_landing_hit(World& w, const SweepHit& hit) {
    auto* phys = w.get_object(hit.component, "PhysMaterialOverride");
    if (!phys) phys = hit.producer_phys_material;
    // ALC3 primitive hits retain the component, not the PC body material.
    if (!phys && (hit.source == CollisionSource::Convex || hit.source == CollisionSource::Box ||
                  hit.source == CollisionSource::Sphere)) {
        auto* mesh = w.get_object(hit.component, "StaticMesh");
        auto* body = mesh ? w.linker().find_export_child(mesh, names().make("RB_BodySetup")) : nullptr;
        phys = w.get_object(body, "PhysMaterial");
    }
    if (!phys) phys = w.get_object(hit.material_interface, "PhysMaterial");
    auto* property = w.get_object(phys, "PhysicalMaterialProperty");
    return property && apt::is_a(property, "TdPhysicalMaterialProperty") &&
           w.get_bool(property, "bEnableSoftLanding");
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
    // T#14105 flattens the cylinder to five units but keeps its radius.
    const float r = w.get_float(cylinder, "CollisionRadius");
    if (movement_hit(w, pawn, pos, end, {r, r, 5.f}, 0x24c6, hit) && hit.normal.z > .9f &&
        is_soft_landing_hit(w, hit)) {
        w.set_bool(move, "bLastLandingWasOnSoftObject", true);
        auto* material = hit.material_interface;
        if (material && material->is_a(w.linker().find_class("Engine.MaterialInstance")))
            w.set_object(move, "SoftLandingMaterialInstance", material);
        soft = 1;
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

bool move_actor_delta(World& w, Object* actor, Vec3 delta) {
    if (!w.is_live(actor)) return false;
    const auto pos = w.get_vec(actor, "Location");
    Vec3 end{pos.x + delta.x, pos.y + delta.y, pos.z + delta.z};
    auto* cylinder = cylinder_of(w, actor);
    if (cylinder && collision_world() && w.get_bool(actor, "bCollideWorld")) {
        const float radius = w.get_float(cylinder, "CollisionRadius");
        const float height = w.get_float(cylinder, "CollisionHeight");
        const auto filter = blocking_volume_trace_filter(actor);
        LineTraceQuery query{};
        query.filter = &filter;
        SweepHit hit;
        if (collision_world()->sweep_cylinder(pos, end, radius, height, &hit, &delta, &query))
            end = hit.location;
    }
    w.set_vec(actor, "Location", end);
    return end.x != pos.x || end.y != pos.y || end.z != pos.z;
}

void move_actor(Vm& vm, Frame& f, Object* actor, uint8_t* result) {
    Vec3 delta{};
    vm.get_struct(f, &delta, sizeof delta);
    vm.finish(f);
    const uint32_t moved = move_actor_delta(*vm.world, actor, delta) ? 1u : 0u;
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

void get_aim_mode(Vm& vm, Frame& f, Object* move, uint8_t* result) {
    const bool check_view = vm.get_bool(f);
    vm.finish(f);
    auto& w = *vm.world;
    // UTdMove (0x011f2d70) normally returns the configured AimMode.
    // UTdMove_Climb (0x011f30e0) also checks for looking over a shoulder.
    auto mode = w.get_byte(move, "AimMode");
    if (check_view && move->is_a(w.linker().find_class("TdGame.TdMove_Climb"))) {
        auto* pawn = w.get_object(move, "PawnOwner");
        if (auto* controller = w.get_object(pawn, "Controller")) {
            const int yaw = signed_yaw(w.get_rot(controller, "Rotation").yaw - w.get_rot(pawn, "Rotation").yaw);
            auto* p = w.prop_of(move, "StartTurningAngle");
            if (!p || p->pk != PropKind::Int) vm.fail(&f, "missing TdMove_Climb.StartTurningAngle");
            int32_t turn;
            std::memcpy(&turn, move->props + p->offset, sizeof turn);
            if (yaw > turn) mode = 1;
            if (yaw < -turn) mode = 0;
        }
    }
    if (result) *result = mode;
}

void update_leg_matrix(Vm& vm, Frame& f, Object* pawn, uint8_t*) {
    const int yaw = vm.get_int(f);
    vm.finish(f);
    auto& w = *vm.world;
    auto* mesh = component(w, pawn, "Mesh");
    auto* local = w.prop_of(mesh, "LocalToWorld");
    auto* legs = w.prop_of(mesh, "LocalToLegRotatedWorld");
    float matrix[4][4];
    if (!mesh || !local || !legs || local->size() != sizeof matrix || legs->size() != sizeof matrix)
        vm.fail(&f, "missing PC leg matrix");
    // 0x012ba830 pre-multiplies LocalToWorld. The PC mesh's vertical
    // axis is Y, so the actor-relative yaw is the first rotator component.
    std::memcpy(matrix, mesh->props + local->offset, sizeof matrix);
    const auto angle = signed_yaw(yaw - w.get_rot(pawn, "Rotation").yaw);
    const float c = UeMath::get().cos_u(angle), s = UeMath::get().sin_u(angle);
    for (int i = 0; i < 4; ++i) {
        const float x = matrix[0][i], z = matrix[2][i];
        matrix[0][i] = c*x + s*z;
        matrix[2][i] = c*z - s*x;
    }
    std::memcpy(mesh->props + legs->offset, matrix, sizeof matrix);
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

struct Spline {
    const Vec3* points;
    int count;

    Spline(World& w, Object* volume) {
        auto* p = w.prop_of(volume, "SplineLocations");
        auto* inner = p && p->pk == PropKind::Array ? prop_inner(p) : nullptr;
        if (!inner || inner->pk != PropKind::Struct || prop_element_stride(inner) != sizeof(Vec3))
            throw VmError{"unexpected movement spline layout"};
        ScriptArray a;
        std::memcpy(&a, volume->props + p->offset, sizeof a);
        points = static_cast<const Vec3*>(a.data);
        count = a.num;
        if (count < 2 || !points) throw VmError{"missing movement spline samples"};
    }
};

// v536 0x012a9580: derivative of the quadratic through Start/Middle/End.
Vec3 slope(World& w, Object* volume, float t) {
    const auto a = w.get_vec(volume, "Start"), b = w.get_vec(volume, "Middle"), c = w.get_vec(volume, "End");
    Vec3 d{(1-t)*(b.x-a.x) + t*(c.x-b.x), (1-t)*(b.y-a.y) + t*(c.y-b.y),
           (1-t)*(b.z-a.z) + t*(c.z-b.z)};
    const float len = detmath::sqrt(d.x*d.x + d.y*d.y + d.z*d.z);
    return len > 0 ? Vec3{d.x/len, d.y/len, d.z/len} : Vec3{};
}

void spline_slope(Vm& vm, Frame& f, Object* volume, uint8_t* result) {
    const float param = vm.get_float(f);
    vm.finish(f);
    const auto d = slope(*vm.world, volume, param);
    if (result) std::memcpy(result, &d, sizeof d);
}

void closest_on_spline(Vm& vm, Frame& f, Object* volume, uint8_t*) {
    Vec3 pos{}, point{};
    float t = 0;
    vm.get_struct(f, &pos, sizeof pos);
    auto* out = vm.get_ref(f, reinterpret_cast<uint8_t*>(&point));
    auto* param = vm.get_ref(f, reinterpret_cast<uint8_t*>(&t));
    const int hint = vm.get_int(f);
    vm.finish(f);
    const Spline path(*vm.world, volume);
    t = me_closest_spline_point(path.points, path.count, pos, point, hint);
    if (out != reinterpret_cast<uint8_t*>(&point)) std::memcpy(out, &point, sizeof point);
    if (param != reinterpret_cast<uint8_t*>(&t)) std::memcpy(param, &t, sizeof t);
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

uint8_t wall_leg_placement(World& w, Object* move) {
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
    return free;
}

void check_legs(Vm& vm, Frame& f, Object* move, uint8_t* result) {
    vm.finish(f);
    const auto type = wall_leg_placement(*vm.world, move);
    if (result) *result = type;
}

void hanging_free(Vm& vm, Frame& f, Object* move, uint8_t* result) {
    vm.finish(f);
    auto& w = *vm.world;
    // 0x011f2e90: sloped ledges use the supported animation.
    const uint32_t free = w.get_byte(move, "GrabType") == 1 && !w.get_bool(move, "bSlopedLedge");
    if (result) std::memcpy(result, &free, sizeof free);
}

Object* volume_at(World& w, Vec3 loc, const char* type) {
    const auto* cls = w.linker().find_class(type);
    if (!cls) return nullptr;
    // PC 0x011f9ba0 tests the ledge point with zero extent. The bounding
    // box of a diagonal cable can also cover unrelated rooftops.
    size_t i = 0;
    while (auto* a = w.next_actor_of_class(cls, &i))
        if (w.is_live(a) && volume_contains_point(w, a, loc)) return a;
    return nullptr;
}

void exclusion_volume(Vm& vm, Frame& f, Object*, uint8_t* result) {
    Vec3 loc{};
    vm.get_struct(f, &loc, sizeof loc);
    vm.finish(f);
    auto* found = volume_at(*vm.world, loc, "TdGame.TdMovementExclusionVolume");
    if (result) std::memcpy(result, &found, sizeof found);
}

struct Lip {
    Vec3 edge{}, normal{}, up{};
    Object* actor = nullptr;
    bool excludes_hands = false, excludes_feet = false;
    Object* volume = nullptr;

    // GOG 0x011f4050. The v536 actor properties really are named
    // bExlude*. PrimitiveComponents use separate bDeny* bits.
    void set_contact(World& w, const SweepHit& hit) {
        auto* owner = w.get_object(hit.component, "Owner");
        actor = owner ? owner : hit.actor;
        auto excluded = [&](const char* flag, const char* deny) {
            return w.get_bool(hit.actor, flag) ||
                   (owner && owner != hit.actor && w.get_bool(owner, flag)) ||
                   w.get_bool(hit.component, deny);
        };
        excludes_hands = excluded("bExludeHandMoves", "bDenyHandMoves");
        excludes_feet = excluded("bExludeFootMoves", "bDenyFootMoves");
    }
};

// Marshal the reflected struct: pointers and packed bools have different
// offsets on host and Vita.
void write_ledge(Vm& vm, Frame& f, Struct* type, uint8_t* out, const Lip& lip) {
    auto put = [&](const char* key, const auto& value) {
        auto* p = type->find_prop(names().make(key));
        if (!p || p->size() != int(sizeof value)) vm.fail(&f, "invalid ledge hit field");
        std::memcpy(out + p->offset, &value, sizeof value);
    };
    put("MoveActor", lip.actor);
    put("MoveNormal", lip.normal);
    put("LedgeLocation", lip.edge);
    put("LedgeNormal", lip.up);
    for (auto* key : {"FeetExcluded", "HandsExcluded"}) {
        auto* p = type->find_prop(names().make(key));
        if (!p || p->pk != PropKind::Bool) vm.fail(&f, "invalid ledge exclusion");
        bool_set(p, out + p->offset, key[0] == 'F' ? lip.excludes_feet : lip.excludes_hands);
    }
}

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
    Lip lip{contact, n, upper.normal};
    lip.set_contact(w, hit);
    write_ledge(vm, f, type, out, lip);
    if (result) *result = Side ? 1 : side;
}

bool trace_lip(World& w, Object* pawn, Vec3 start, Vec3 end, Vec3 extent, Lip& lip) {
    SweepHit wall, top;
    if (!movement_hit(w, pawn, start, end, extent, 0x24ce, wall) ||
        wall.time <= 0 || std::fabs(wall.normal.z) > .2f) return false;
    const auto n = wall.normal;
    const float dx = end.x - start.x, dy = end.y - start.y;
    const float dot = -(n.x * dx + n.y * dy);
    if (dot <= 0) return false;
    const float reach = relative_extent(extent.x, n.x, n.y) / dot;
    const float depth = w.get_float(pawn, "LedgeFindDepth");
    Vec3 edge{wall.location.x + dx * reach, wall.location.y + dy * reach, wall.location.z};
    // Result 1 is a wall without a reachable top. It can still start a climb.
    lip = {edge, n};
    lip.set_contact(w, wall);
    Vec3 a{edge.x - n.x * depth, edge.y - n.y * depth, edge.z + extent.z};
    const Vec3 b{a.x, a.y, edge.z - extent.z};
    if (!movement_hit(w, pawn, a, b, {}, 0x24ce, top)) return false;
    if (top.time <= 0) {
        // 0x011f4eb5 retries a start contact from halfway down the box.
        a.z = edge.z;
        if (!movement_hit(w, pawn, a, b, {}, 0x24ce, top) || top.time <= 0) return false;
    }
    if (top.normal.z <= 0) return false;
    // A two-sided ray can start inside the parapet and find the floor
    // behind it. If the original wall still covers that floor, this is a
    // wall hit, not a reachable top. Keep looking as the hands rise.
    if (wall.component != top.component) {
        const float h = top.location.z + kContactSkin;
        SweepHit cover;
        if (movement_hit(w, pawn, {start.x, start.y, h}, {a.x, a.y, h}, {}, 0x24ce, cover) &&
            cover.component == wall.component) return false;
    }
    lip.edge.z = top.location.z;
    lip.up = top.normal;
    lip.set_contact(w, top);
    return true;
}

bool hand_plant(World& w, Object* pawn, Object* move, Vec3 origin, Lip& lip,
                float x, float y, float distance) {
    const float width = .5f * w.get_float(move, "HandPlantExtentCheckWidth");
    origin.z += w.get_float(move, "HandPlantCheckHeight") - actor_shape(w, pawn).half_extent.z;
    const Vec3 end{origin.x + x * distance, origin.y + y * distance, origin.z};
    return trace_lip(w, pawn, origin, end, {width, width, w.get_float(move, "HandPlantExtentCheckHeight")}, lip);
}

bool hand_plant(World& w, Object* pawn, Object* move, Vec3 origin, Lip& lip) {
    const int yaw = w.get_rot(pawn, "Rotation").yaw;
    return hand_plant(w, pawn, move, origin, lip, UeMath::get().cos_u(yaw), UeMath::get().sin_u(yaw),
                      w.get_float(move, "HandPlantCheckDistance"));
}

float dot3(Vec3 a, Vec3 b) {
    return a.x*b.x + a.y*b.y + a.z*b.z;
}

// TdPhysicsMove 0x012053a0: both hand boxes must find the same kind of
// contact. A corner or a thin post under one hand is not a two-hand ledge.
bool hand_pair(World& w, Object* pawn, Object* move, Vec3 pos, float x, float y, Lip& lip, float reach = 0.f) {
    const auto shape = actor_shape(w, pawn).half_extent;
    const float width = .5f * w.get_float(move, "HandPlantExtentCheckWidth");
    const float span = shape.x - width;
    const Vec3 left{pos.x - y*span, pos.y + x*span, pos.z};
    const Vec3 right{pos.x + y*span, pos.y - x*span, pos.z};
    Lip a{}, b{};
    if (reach <= 0.f) reach = w.get_float(move, "HandPlantCheckDistance");
    const bool top = hand_plant(w, pawn, move, left, a, x, y, reach);
    if (!a.actor || (top ? a.excludes_hands : a.excludes_feet)) return false;
    // 0x01205b42 tests the first contact, before averaging the two
    // hand positions. A wall-only hit reads the inherited actor bit.
    a.volume = volume_at(w, a.edge, "TdGame.TdMovementExclusionVolume");
    if (a.volume && w.get_bool(a.volume, top ? "bExcludeHandMoves" : "bExludeFootMoves")) return false;
    if (w.get_float(pawn, "bIllegalLedgeTimer") > 0 &&
        dot3(a.normal, w.get_vec(pawn, "IllegalLedgeNormal")) > .98f) return false;
    if (hand_plant(w, pawn, move, right, b, x, y, reach) != top || !b.actor) return false;
    // The thin upward sweep in 0x011f4b1f rejects a blocked approach.
    // Defer it until both forward probes hit, avoiding four casts in open air.
    const float height = pos.z + w.get_float(move, "HandPlantCheckHeight") - shape.z;
    const float half = w.get_float(move, "HandPlantExtentCheckHeight") - 1.f;
    for (const Vec3 p : {left, right}) {
        SweepHit block;
        if (movement_hit(w, pawn, {p.x, p.y, height - half}, {p.x, p.y, height + half},
                         {width, width, 1}, 0x24c6, block) && block.time > 0) return false;
    }
    const Vec3 delta{b.edge.x - a.edge.x, b.edge.y - a.edge.y, b.edge.z - a.edge.z};
    const float length = detmath::sqrt(dot3(delta, delta));
    const float horizontal = detmath::sqrt(delta.x*delta.x + delta.y*delta.y);
    if (std::fabs(dot3(a.normal, b.normal)) < .95f ||
        std::fabs(a.normal.x*delta.x + a.normal.y*delta.y) > .25f*horizontal ||
        (top && (std::fabs(dot3(a.up, b.up)) < .99f || std::fabs(dot3(a.up, delta)) > .25f*length)))
        return false;
    lip = a;
    lip.edge = {a.edge.x + .5f*delta.x, a.edge.y + .5f*delta.y, a.edge.z + .5f*delta.z};
    return top;
}

void set_ledge_result(World& w, Object* pawn, int32_t value) {
    auto* p = w.prop_of(pawn, "MoveLedgeResult");
    if (!p || p->pk != PropKind::Int) throw VmError{"unexpected TdPawn.MoveLedgeResult"};
    std::memcpy(pawn->props + p->offset, &value, sizeof value);
}

void detect_hand_plant(Vm& vm, Frame& f, Object* move, uint8_t* result) {
    vm.finish(f);
    auto& w = *vm.world;
    auto* pawn = w.get_object(move, "PawnOwner");
    const auto edge = w.get_vec(pawn, "MoveLedgeLocation");
    const auto n = w.get_vec(pawn, "MoveNormal");
    const float r = actor_shape(w, pawn).half_extent.x;
    // 0x012062c0 reuses the hand box one radius out and 215 uu above contact.
    const Vec3 origin{edge.x + n.x*r, edge.y + n.y*r, edge.z + n.z*r + 215.f};
    Lip lip{};
    const uint32_t found = hand_plant(w, pawn, move, origin, lip) &&
                           lip.up.z >= w.get_float(move, "MinLegdeZNormal");
    set_ledge_result(w, pawn, found ? 2 : lip.actor ? 1 : 0);
    if (found) w.set_vec(move, "PossibleEdgeDestination", lip.edge);
    if (result) std::memcpy(result, &found, sizeof found);
}

// UTdMove::FindLedge (0x011f4160, ex=false -> 0/1) and
// UTdMove::FindLedgeEx (0x011f47a0, ex=true -> 0/1/2).
// Reuses one local SweepHit so miss semantics (Time=1, Actor=null, retaining
// Location and Component) match PC 0x011f4f98.
int32_t query_ledge(World& w, Object* pawn, Vec3 start, Vec3 end, Vec3 extent, bool ex, Lip& lip) {
    if (!pawn || !collision_world()) return 0;
    const float depth = w.get_float(pawn, "LedgeFindDepth");
    const Vec3 d{end.x - start.x, end.y - start.y, end.z - start.z};
    const Vec3 dir = pc_flat_normal(pc_safe_normal(d, /*zyx_order=*/true));
    SweepHit hit{};
    if (ex) {
        const float h = extent.z - 1.f;
        if (pc_local_trace(w, pawn, hit,
                           {start.x, start.y, start.z + h},
                           {start.x, start.y, start.z - h},
                           {extent.x, extent.y, 1.f}, 0x24c6) &&
            hit.time > 0.f)
            return 0;
    }
    if (!pc_local_trace(w, pawn, hit, end, start, extent, 0x24ce) || !(hit.time > 0.f)) return 0;
    const Vec3 wall = hit.normal;
    const Vec3 n = pc_flat_normal(wall);
    const float ax = std::fabs(n.x), ay = std::fabs(n.y);
    const float m = (ax >= ay) ? ax : ay;
    const float k = m * m;
    const float k_clamped = (k < 1.f) ? k : 1.f;
    constexpr float kDiag = 0.8284270167350769f;  // 0x3F5413CB
    float reach = float((1.0 + std::sqrt(1.0 - double(k_clamped)) * double(m) * double(kDiag)) *
                        double(extent.x));
    const double dot_abs = std::fabs(double(n.x) * double(dir.x) +
                                     (double(n.z) * double(dir.z) + double(dir.y) * double(n.y)));
    const float dot_abs_f = float(dot_abs);
    if (dot_abs > 0.0) reach /= dot_abs_f;
    Vec3 lip_pos{hit.location.x + dir.x * reach,
                 hit.location.y + dir.y * reach,
                 hit.location.z + dir.z * reach};
    Vec3 a{lip_pos.x - n.x * depth, lip_pos.y - n.y * depth, lip_pos.z - n.z * depth + extent.z};
    Vec3 b{a.x, a.y, a.z - extent.z * 2.f};
    bool point_hit = pc_local_trace(w, pawn, hit, b, a, {}, 0x24ce);
    if (!ex && (!point_hit || !(hit.time > 0.f))) return 0;
    if (ex && point_hit && !(hit.time > 0.f)) {
        a.z -= (a.z - b.z) * 0.5f;
        if (!pc_local_trace(w, pawn, hit, b, a, {}, 0x24ce)) return 0;
        point_hit = (hit.time > 0.f);
    }
    lip_pos.z = hit.location.z;
    lip = {lip_pos, wall, point_hit ? hit.normal : wall};
    lip.set_contact(w, hit);
    return ex ? (point_hit ? 2 : 1) : 1;
}

template<bool Ex>
void find_ledge_native(Vm& vm, Frame& f, Object* move, uint8_t* result) {
    auto* type = static_cast<Struct*>(vm.linker().find("TdGame.TdPawn.LedgeHitInfo", "ScriptStruct"));
    uint8_t tmp[128]{};
    if (!type || type->props_size > int(sizeof tmp)) vm.fail(&f, "unexpected LedgeHitInfo");
    auto* out = vm.get_ref(f, tmp);
    Vec3 start{}, end{}, extent{};
    vm.get_struct(f, &start, sizeof start);
    vm.get_struct(f, &end, sizeof end);
    vm.get_struct(f, &extent, sizeof extent);
    vm.finish(f);
    auto& w = *vm.world;
    Lip lip{};
    const int32_t code = query_ledge(w, w.get_object(move, "PawnOwner"), start, end, extent, Ex, lip);
    if (code != 0) write_ledge(vm, f, type, out, lip);
    if (result) std::memcpy(result, &code, sizeof code);
}

// CheckContextMove runs inside PlayerTick. Give the native the current
// world's nonblocking brushes only for the lifetime of that input tick.
struct LadderQueries {
    MeWorld& session;
    const MeLadders& ladders;
    static thread_local const LadderQueries* current;
    const LadderQueries* previous;
    LadderQueries(MeWorld& s, const MeLadders& l) : session(s), ladders(l), previous(current) { current = this; }
    ~LadderQueries() { current = previous; }
};
thread_local const LadderQueries* LadderQueries::current = nullptr;

// UTdMove_GrabTransfer 0x01208060 -> 0x012053a0. A ladder has no source
// ledge. Find both handholds from the current grip, even if a previous
// transfer left a look-at point in MoveLedgeLocation.
bool ladder_exit_lip(World& w, Object* pawn, Object* move, uint8_t hint, int yaw, Lip& lip) {
    const auto body = actor_shape(w, pawn->cls->cdo).half_extent;
    const float width = .5f * w.get_float(move, "HandPlantExtentCheckWidth");
    const float reach = hint == 3 ? 2 * body.x : w.get_float(move, "Allowed2DTransferDistance");
    const Vec3 extent{width, width, w.get_float(move, "HandPlantExtentCheckHeight")};
    const float x = UeMath::get().cos_u(yaw), y = UeMath::get().sin_u(yaw);
    auto pos = w.get_vec(pawn, "Location");
    pos.z += w.get_float(move, "HandPlantCheckHeight") + (hint == 3 ? body.z : -body.z);
    const auto hand = [&](float offset, Lip& out) {
        const Vec3 a{pos.x - y*offset, pos.y + x*offset, pos.z};
        return trace_lip(w, pawn, a, {a.x + x*reach, a.y + y*reach, a.z}, extent, out);
    };
    Lip other{};
    if (!hand(width - body.x, lip) || !hand(body.x - width, other)) return false;
    const auto dot = [](Vec3 a, Vec3 b) { return a.x*b.x + a.y*b.y + a.z*b.z; };
    const Vec3 delta{other.edge.x - lip.edge.x, other.edge.y - lip.edge.y, other.edge.z - lip.edge.z};
    if (std::fabs(dot(lip.up, other.up)) < .99f ||
        std::fabs(dot(lip.up, delta)) > .25f * detmath::sqrt(dot(delta, delta))) return false;
    lip.edge = {lip.edge.x + .5f*delta.x, lip.edge.y + .5f*delta.y, lip.edge.z + .5f*delta.z};
    if (hint != 3) return dot(lip.normal, w.get_vec(pawn, "MoveNormal")) <= .99f;
    const float rise = lip.edge.z - w.get_vec(pawn, "MoveLedgeLocation").z;
    return rise >= 1.f && rise <= w.get_float(move, "AllowedZTransferDistance");
}

void grab_transfer(Vm& vm, Frame& f, Object* move, uint8_t* result) {
    Vec3 scratch[4]{};
    uint8_t* out[4];
    for (int i = 0; i < 4; ++i) out[i] = vm.get_ref(f, reinterpret_cast<uint8_t*>(&scratch[i]));
    vm.finish(f);
    const uint32_t no = 0;
    if (result) std::memcpy(result, &no, sizeof no);
    auto& w = *vm.world;
    auto* pawn = w.get_object(move, "PawnOwner");
    auto* pc = w.get_object(pawn, "Controller");
    if (!pc) return;
    // 0x0120c1a0: discard hints outside the controller's view sector.
    const auto view = w.get_rot(pc, "Rotation");
    const auto facing = w.get_rot(pawn, "Rotation");
    const int yaw = signed_yaw(view.yaw - facing.yaw);
    auto hint = w.get_byte(pawn, "MoveActionHint");
    if ((hint == 3 && std::abs(yaw) > 8192) || (hint == 1 && (yaw < -16384 || yaw > 8192)) ||
        (hint == 2 && (yaw < -8192 || yaw > 16384)) || hint > 3) hint = 0;
    Vec3 ladder[3];
    auto* q = LadderQueries::current;
    if (q && &q->session.world == &w && q->ladders.transfer(q->session, pawn, move, hint, ladder)) {
        w.set_byte(move, "TransferHint", hint);
        for (int i = 0; i < 3; ++i) std::memcpy(out[i], &ladder[i], sizeof(Vec3));
        if (result) put_bool(result, true);
        return;
    }
    const auto to_ledge = [&](const Lip& lip, float radius, float height) {
        const float distance = relative_extent(radius, lip.normal.x, lip.normal.y);
        const Vec3 dest{lip.edge.x + distance * lip.normal.x, lip.edge.y + distance * lip.normal.y,
                        lip.edge.z - height};
        const Vec3 values[]{dest, lip.normal, lip.edge, lip.up};
        for (int i = 0; i < 4; ++i) std::memcpy(out[i], &values[i], sizeof(Vec3));
        w.set_byte(move, "TransferMove", 14);
        if (result) put_bool(result, true);
    };
    if (w.get_byte(pawn, "MovementState") == 21) {
        if (!hint && signed_yaw(view.pitch - facing.pitch) > 4096 && std::abs(yaw) < 8192) hint = 3;
        w.set_byte(move, "TransferHint", hint);
        const int angle = hint ? facing.yaw + (hint == 1 ? -16384 : hint == 2 ? 16384 : 0) : view.yaw;
        Lip lip{};
        if (ladder_exit_lip(w, pawn, move, hint, angle, lip)) {
            const auto body = actor_shape(w, pawn->cls->cdo).half_extent;
            to_ledge(lip, body.x, w.get_vec(move_at(w, pawn, 3), "GrabDesiredLedgeOffset").z);
        }
        return;
    }
    if (!hint && signed_yaw(view.pitch - facing.pitch) > 4096 && std::abs(yaw) < 16382) hint = 3;
    w.set_byte(move, "TransferHint", hint);
    if (!hint) return;

    // Ledge-to-ledge branch. A pull-up is *not* a transfer to the same lip.
    const auto edge = w.get_vec(pawn, "MoveLedgeLocation");
    const auto pos = w.get_vec(pawn, "Location");
    const float range = w.get_float(move, "Allowed2DTransferDistance");
    const float rise = w.get_float(move, "AllowedZTransferDistance");
    const int direction = facing.yaw + (hint == 1 ? -16384 : hint == 2 ? 16384 : 0);
    const auto& math = UeMath::get();
    Vec3 start{pos.x, pos.y, edge.z + (hint == 3 ? rise * .5f : 0)};
    const Vec3 end{pos.x + range * math.cos_u(direction), pos.y + range * math.sin_u(direction), start.z};
    const float width = w.get_float(move, "HandPlantExtentCheckWidth");
    Lip lip{};
    if (!trace_lip(w, pawn, start, end, {width, width, hint == 3 ? rise * .5f : rise}, lip) ||
        std::fabs(lip.edge.z - edge.z) > rise || (hint == 3 && lip.edge.z <= edge.z + width)) return;
    const auto offset = w.get_vec(move_at(w, pawn, 14), "GrabDesiredLedgeOffset");
    to_ledge(lip, offset.x, offset.z);
}

bool try_wall_climb(World& w, Object* pawn, const Lip& lip, bool has_top) {
    // UTdMove_WallClimb vtable +0x128 (0x011f5000) is not the inherited
    // CanDoMove script. Require an up hint and an ascending frontal approach.
    auto* pc = w.get_object(pawn, "Controller");
    auto* climb = move_at(w, pawn, 6);
    if (!pc || !climb || w.get_byte(pawn, "MoveActionHint") != 3) return false;
    const auto pos = w.get_vec(pawn, "Location");
    const auto v = w.get_vec(pawn, "Velocity");
    const float dx = lip.edge.x - pos.x, dy = lip.edge.y - pos.y;
    const float reach = w.get_float(climb, "WallClimbingMaxDistance2D");
    const float speed = detmath::sqrt(v.x*v.x + v.y*v.y);
    if (dx*dx + dy*dy > reach*reach || speed <= 0 || speed < w.get_float(climb, "WallClimbingVelocityStartLimit") ||
        v.z <= 0) return false;
    const auto& math = UeMath::get();
    const int view = w.get_rot(pc, "Rotation").yaw;
    const int angle = int(w.get_float(climb, "WallClimbingVerticalStartAngle") * (65536.f/360));
    if (v.x*math.cos_u(view) + v.y*math.sin_u(view) < 0 ||
        -(v.x*lip.normal.x + v.y*lip.normal.y) < speed*math.cos_u(angle)) return false;
    const auto extent = actor_shape(w, pawn).half_extent;
    if (has_top && lip.edge.z - pos.z + extent.z < w.get_float(climb, "MinWallHeight")) return false;
    const float z = pos.z + extent.z - 64.f;
    SweepHit face;
    if (!movement_hit(w, pawn, {pos.x,pos.y,z}, {lip.edge.x - 8*lip.normal.x,lip.edge.y - 8*lip.normal.y,z},
                      {}, 0x24ce, face) || std::fabs(face.normal.z) > .2f) return false;
    Lip contact{};
    contact.set_contact(w, face);
    if (contact.excludes_feet) return false;
    w.set_vec(pawn, "MoveNormal", lip.normal);
    w.set_vec(pawn, "MoveLedgeLocation", lip.edge);
    w.set_vec(pawn, "MoveLedgeNormal", lip.up);
    w.set_object(pawn, "MovementActor", contact.actor);
    return set_move(w, pawn, 6);
}

bool can_reach_grab(World& w, Object* pawn, Object* grab, const Lip& lip, Vec3 pos, Vec3 v, float facing) {
    // UTdMove_IntoGrab::CanDoMove (0x011f9c30) measures to the hanging
    // height, including the vertical distance left to descend. The forward
    // approach speed controls reach even after contact kills horizontal speed.
    if (w.get_float(pawn, "EvadeTimer") > 0) return false;
    const float dx = lip.edge.x - pos.x, dy = lip.edge.y - pos.y;
    const float dz = lip.edge.z - pos.z;
    const float hang = dz - w.get_vec(grab, "GrabDesiredLedgeOffset").z;
    const float d2 = dx*dx + dy*dy;
    const float approach = d2 < 1.e-8f ? 0.f : (v.x*dx + v.y*dy) / detmath::sqrt(d2);
    const float reach = w.get_float(grab, "IntoGrabMaxDistance") * std::clamp(.005f*approach, .4f, 1.f);
    if (d2 + hang*hang > reach*reach || dz < 0 || lip.up.z < w.get_float(grab, "GrabMinGrabableZNormal"))
        return false;
    if (v.z >= 0) {
        if (w.get_byte(pawn, "MovementState") != 6 || dz > actor_shape(w, pawn).half_extent.z) return false;
    } else if (hang > 0) return false;
    if (facing < UeMath::get().cos_u(int(w.get_float(grab, "IntoGrabMaxAngle") * 65536.f / 360)) ||
        -dot3(v, lip.normal) < w.get_float(grab, "IntoGrabMinInitialAlignSpeed")) return false;
    return !volume_at(w, lip.edge, "TdGame.TdMovementVolume");
}

// IntoGrab overrides TdPhysicsMove's automatic move check (0x012063f0).
// The query can report a new lip, but it must not overwrite the handhold
// while the last alignment step or a grab transfer is in progress.
void adjust_grab(World& w, Object* pawn, Object* grab) {
    const auto v = w.get_vec(pawn, "Velocity");
    if (w.get_byte(pawn, "OldMovementState") == 31 ||
        (std::fabs(v.x) < .0001f && std::fabs(v.y) < .0001f && std::fabs(v.z) < .0001f)) return;
    const auto pos = w.get_vec(pawn, "Location");
    const auto yaw = w.get_rot(pawn, "Rotation").yaw;
    const auto x = UeMath::get().cos_u(yaw), y = UeMath::get().sin_u(yaw);
    Lip lip{};
    const bool top = hand_pair(w, pawn, grab, pos, x, y, lip);
    set_ledge_result(w, pawn, top ? 2 : lip.actor ? 1 : 0);
    if (!top) return;

    const auto goal = w.get_vec(pawn, "MoveLocation");
    const float dx = pos.x - goal.x, dy = pos.y - goal.y;
    const float limit = w.get_float(grab, "MinGrabLedgeAdjustDistance");
    if (dx*dx + dy*dy <= limit*limit) return;
    // The native predicate at +0x128 still sees the previous contact.
    const Lip old{w.get_vec(pawn, "MoveLedgeLocation"), w.get_vec(pawn, "MoveNormal"),
                  w.get_vec(pawn, "MoveLedgeNormal")};
    if (!can_reach_grab(w, pawn, grab, old, pos, v, -(x*old.normal.x + y*old.normal.y))) return;

    const auto n = lip.normal;
    const float length = detmath::sqrt(n.x*n.x + n.y*n.y);
    if (length < .0001f) return;
    const float radius = relative_extent(actor_shape(w, pawn).half_extent.x, n.x/length, n.y/length);
    const Vec3 target{lip.edge.x + n.x/length*radius, lip.edge.y + n.y/length*radius,
                      lip.edge.z - w.get_vec(grab, "GrabDesiredLedgeOffset").z};
    w.set_vec(pawn, "MoveLedgeLocation", lip.edge);
    w.set_vec(pawn, "MoveLedgeNormal", lip.up);
    w.set_vec(pawn, "MoveNormal", n);
    w.set_vec(grab, "PreciseLocation", target);
    w.set_vec(pawn, "MoveLocation", target);
}

void check_auto_moves(World& w, Object* pawn, Object* move) {
    // The native physics-move check (0x01206f60) tests 81 and 9 on
    // ledge result 2, even for the challenge named "SpeedVault".
    const auto velocity = w.get_vec(pawn, "Velocity");
    if (std::fabs(velocity.x) < .0001f && std::fabs(velocity.y) < .0001f && std::fabs(velocity.z) < .0001f)
        return;
    if (w.get_byte(w.get_object(pawn, "MyWeapon"), "WeaponType") == 1) return;
    const bool can_climb = w.get_bool(move, "bCheckForWallClimb");
    if (can_climb) {
        auto* run = move_at(w, pawn, 40);
        if (can_do_move(w, run)) {
            const auto side = w.get_byte(run, "NextMove");
            if ((side == 4 || side == 5) && set_move(w, pawn, side)) return;
        }
    }
    set_ledge_result(w, pawn, 0);
    const bool can_grab = w.get_bool(move, "bCheckForGrab");
    const bool can_vault = w.get_bool(move, "bCheckForVaultOver");
    if ((!can_climb && !can_grab && !can_vault) ||
        w.get_float(move, "MoveActiveTime") <= w.get_float(move, "bDelayTimeCheckAutoMoves")) return;
    const auto pos = w.get_vec(pawn, "Location");
    const int yaw = w.get_rot(pawn, "Rotation").yaw;
    const float x = UeMath::get().cos_u(yaw), y = UeMath::get().sin_u(yaw);
    Lip lip{};
    bool top = hand_pair(w, pawn, move, pos, x, y, lip);
    if (top && can_climb && lip.up.z < w.get_float(move_at(w, pawn, 6), "MinLegdeZNormal")) {
        // A downward ray can clip the bevel on the wall itself, not a top.
        lip.edge.z = pos.z - actor_shape(w, pawn).half_extent.z + w.get_float(move, "HandPlantCheckHeight");
        lip.up = {};
        top = false;
    }
    set_ledge_result(w, pawn, top ? 2 : lip.actor ? 1 : 0);
    if (!lip.actor) return;
    // A successful wall or ledge query replaces both exclusions and
    // the previous volume before the climb, vault and grab decisions.
    w.set_vec(pawn, "MoveNormal", lip.normal);
    w.set_vec(pawn, "MoveLedgeLocation", lip.edge);
    w.set_vec(pawn, "MoveLedgeNormal", lip.up);
    w.set_object(pawn, "MovementActor", lip.actor);
    w.set_bool(pawn, "bFoundLedgeExcludesHandMoves", lip.excludes_hands);
    w.set_bool(pawn, "bFoundLedgeExcludesFootMoves", lip.excludes_feet);
    w.set_object(pawn, "MovementExclusionVolume", lip.volume);
    if (can_climb && try_wall_climb(w, pawn, lip, top)) return;
    if (!top) return;
    const float dot = -(lip.normal.x * x + lip.normal.y * y);
    w.set_bool(pawn, "bFoundLedge", true);
    if (can_vault &&
        (request_move(w, pawn, 81) || request_move(w, pawn, 9))) return;
    if (!can_grab) return;
    auto* grab = move_at(w, pawn, 14);
    if (!grab) return;
    if (can_reach_grab(w, pawn, grab, lip, pos, velocity, dot)) {
        const auto offset = w.get_vec(grab, "GrabDesiredLedgeOffset");
        // The hand box can undercut a bevel. Check the full body below
        // the lip too, or the upward pull-up sweep starts inside the wall.
        auto extent = actor_shape(w, pawn).half_extent;
        const float width = w.get_float(move, "HandPlantExtentCheckWidth");
        const float radius = relative_extent(extent.x, lip.normal.x, lip.normal.y);
        const float mid = .5f * (extent.z - offset.z);
        extent.z += .5f * (extent.z + offset.z);
        const Vec3 from{lip.edge.x + lip.normal.x * (radius + width),
                        lip.edge.y + lip.normal.y * (radius + width), lip.edge.z + mid};
        SweepHit body;
        if (movement_hit(w, pawn, from, {lip.edge.x, lip.edge.y, from.z}, extent, 0x24ce, body) &&
            body.time > 0 && body.normal.x * lip.normal.x + body.normal.y * lip.normal.y > .96f) {
            lip.edge.x = body.location.x - lip.normal.x * (radius - kContactSkin);
            lip.edge.y = body.location.y - lip.normal.y * (radius - kContactSkin);
            w.set_vec(pawn, "MoveLedgeLocation", lip.edge);
        }
        request_move(w, pawn, 14);
    }
}

// UTdMove_Grab (0x01207a70, 0x011f7d60). The script starts and stops the
// animation. Its blend weight controls lateral speed along the current face.
void advance_shimmy(World& w, Object* pawn, Object* move, float dt) {
    if (!move) return;
    const auto shimmy = w.get_byte(move, "CurrentShimmyMove");
    if (shimmy == 2) return;  // corner motion comes from the animation root
    const float speed = w.get_float(move, "ShimmyVelocity");
    if (speed == 0.f) return;
    auto anim_weight = [&] {
        auto* node = w.get_object(move, "CustomAnimNode");
        auto* tree = node ? animtree_runtime_for_object(w, node) : nullptr;
        return tree ? tree->node_weight(node) : 0.f;
    };
    // AbortShimmy can leave a fading strafe with a nonzero signed speed.
    // Once idle, don't probe the wall or reuse the slot for the next clip.
    if (shimmy == 3 && (w.get_byte(pawn, "Physics") != PHYS_Flying || anim_weight() <= 0.f)) {
        w.set_float(move, "ShimmyVelocity", 0.f);
        w.set_vec(pawn, "Velocity", {});
        return;
    }
    auto abort = [&](bool force) {
        if (force) w.set_float(move, "ShimmyVelocity", 0.f);
        w.event_parms(move, "AbortShimmy", [&](Function* fn, uint8_t* params) {
            auto* p = fn->find_prop(names().make("bForceVelStop"));
            if (!p || p->pk != PropKind::Bool) throw VmError{"unexpected AbortShimmy signature"};
            bool_set(p, params + p->offset, force);
        });
    };
    const bool left = speed < 0.f;
    const uint8_t action = left ? 12 : 14;
    const auto old_type = w.get_byte(move, "GrabType");
    const auto type = wall_leg_placement(w, move);
    if (type != old_type) {
        w.set_byte(move, "PreviousGrabType", old_type);
        w.set_byte(move, "GrabType", type);
        w.event_parms(move, "UpdateGrabType", [&](Function* fn, uint8_t* params) {
            auto* p = fn->find_prop(names().make("bMovingLeft"));
            if (!p || p->pk != PropKind::Bool) throw VmError{"unexpected UpdateGrabType signature"};
            bool_set(p, params + p->offset, left);
        });
    }
    const auto yaw = w.get_rot(pawn, "Rotation").yaw;
    const float x = UeMath::get().cos_u(yaw), y = UeMath::get().sin_u(yaw);
    const auto pos = w.get_vec(pawn, "Location");
    const float check = left ? -5.f : 5.f;
    const Vec3 from{pos.x - y*check, pos.y + x*check, pos.z};
    auto publish = [&](const Lip& lip) {
        // CanShimmy sweeps from the handhold on the next input tick.
        // Leave the start of that trace on the outside of the wall.
        auto edge = lip.edge;
        edge.x += lip.normal.x * kContactSkin;
        edge.y += lip.normal.y * kContactSkin;
        w.set_vec(pawn, "MoveLedgeLocation", edge);
        w.set_vec(pawn, "MoveLedgeNormal", lip.up);
        w.set_vec(pawn, "MoveNormal", lip.normal);
    };
    Lip lip{};
    if (!hand_pair(w, pawn, move, from, x, y, lip, 30.f)) {
        auto corner_action = [&](Function* fn, uint8_t* params) {
            auto* p = fn->find_prop(names().make("ShimmyAction"));
            if (!p || p->pk != PropKind::Byte) throw VmError{"unexpected ShimmyAction signature"};
            params[p->offset] = action;
        };
        bool can = false;
        w.event_parms(move, "CanShimmyAroundCorner", corner_action, [&](Function* fn, const uint8_t* params) {
            if (auto* p = fn->return_prop) can = bool_get(p, params + p->offset);
        });
        if (can) {
            auto target = w.get_vec(move, "TargetLocation");
            const auto turn = apt::property(move, "TargetYaw").as<int32_t>(PropKind::Int);
            if (hand_pair(w, pawn, move, target, UeMath::get().cos_u(turn), UeMath::get().sin_u(turn), lip)) {
                publish(lip);
                const auto offset = w.get_vec(move, "GrabDesiredLedgeOffset");
                const float extent = offset.x + w.get_float(move, "RelativeExtent");
                target = {lip.edge.x + extent * lip.normal.x, lip.edge.y + extent * lip.normal.y,
                          lip.edge.z + extent * lip.normal.z - offset.z};
                w.set_vec(move, "TargetLocation", target);
                abort(false);
                w.event_parms(move, "StartShimmyAroundCorner", corner_action);
                return;
            }
        }
        abort(true);
        return;
    }
    if (dot3(lip.normal, w.get_vec(pawn, "MoveNormal")) < .98f) {
        abort(true);
        return;
    }
    publish(lip);
    const float weight = anim_weight();
    const Vec3 velocity{-y * speed * weight, x * speed * weight, 0.f};
    w.set_vec(pawn, "Velocity", velocity);
    const float remaining = w.get_float(move, "ShimmyTime") - dt;
    w.set_float(move, "ShimmyTime", remaining);
    if (shimmy != 3 && remaining < 0.f && speed < .0001f) abort(false);
    const Vec3 delta{velocity.x * dt, velocity.y * dt, 0.f};
    // PHYS_Flying skips the shared integrator. Actor.Move uses the same
    // swept cylinder and blocking-volume filter as scripted moves.
    if (weight > 0.f) w.event_parms(pawn, "Move", [&](Function* fn, uint8_t* args) {
        auto* p = fn->find_prop(names().make("Delta"));
        if (!p || p->pk != PropKind::Struct || p->size() != sizeof delta)
            throw VmError{"unexpected Actor.Move ABI"};
        std::memcpy(args + p->offset, &delta, sizeof delta);
    }, {}, true);
}

void advance_wall_climb(World& w, Object* pawn, Object* move, float dt) {
    if (w.get_byte(pawn, "Physics") != PHYS_WallClimbing) return;
    const auto pos = w.get_vec(pawn, "Location");
    const auto n = w.get_vec(pawn, "MoveNormal");
    const auto extent = actor_shape(w, pawn).half_extent;
    const float reach = w.get_float(move, "WallClimbingMaxDistance2D") + extent.x;
    SweepHit face;
    auto v = w.get_vec(pawn, "Velocity");
    if (v.z <= 0 || !movement_hit(w, pawn, pos, {pos.x - n.x*reach, pos.y - n.y*reach, pos.z},
                                   {}, 0x24ce, face) || face.normal.x*n.x + face.normal.y*n.y < .96f) {
        w.event(pawn, "FallingOffWall");
        return;
    }
    const float gap = std::max(0.f, face.time*reach - relative_extent(extent.x,n.x,n.y));
    const float approach = std::max(0.f, -(v.x*n.x + v.y*n.y));
    const bool contact = gap <= approach*dt + kContactSkin;
    const float step = std::min(gap, approach*dt);
    // Wall climbing has its own acceleration. The contact sweep uses
    // the midpoint velocity and 0x012bd651 reconstructs the end velocity.
    const float gravity_step = w.get_float(move, "WallClimbingGravity") * dt;
    const Vec3 delta{-n.x*step, -n.y*step, (v.z - gravity_step)*dt};
    const Vec3 next{pos.x + delta.x, pos.y + delta.y, pos.z + delta.z};
    SweepHit block;
    const auto filter = blocking_volume_trace_filter(pawn);
    LineTraceQuery q{};
    q.filter = &filter;
    if (collision_world()->sweep_cylinder(pos, next, extent.x, extent.z, &block, &delta, &q)) {
        w.event(pawn, "FallingOffWall");
        return;
    }
    w.set_vec(pawn, "Location", next);
    if (contact) {
        v.x = v.y = 0;
        w.set_vec(pawn, "Floor", face.normal);
    }
    v.z -= 2.f * gravity_step;
    w.set_vec(pawn, "Velocity", v);
    // ReachedWall owns the impulse (approach speed, incoming Z, gravity)
    // and the animation rate; never synthesize a jump or a grab here.
    if (contact && !w.get_bool(move, "bHasReachedWall")) w.event(move, "ReachedWall");
    if (move == active_move(w, pawn) && w.get_bool(move, "bHasReachedWall"))
        check_auto_moves(w, pawn, move);
}

void advance_wall_run(World& w, Object* pawn, Object* move, float dt) {
    // 0x012073c0: PHYS_WallRunning (12) is not integrated by physWalking.
    if (w.get_byte(pawn, "Physics") != PHYS_WallRunning) {
        if (w.get_byte(pawn, "Physics") == PHYS_Falling) set_move(w, pawn, 2);
        return;
    }
    auto fall = [&] {
        w.event(pawn, "FallingOffWall");
        if (w.get_byte(pawn, "Physics") == PHYS_WallRunning) actor_set_physics(w, pawn, PHYS_Falling);
    };
    const auto pos = w.get_vec(pawn, "Location");
    const auto shape = actor_shape(w, pawn);
    const auto n = w.get_vec(move, "WallNormal");
    // Retain the two-unit extent of the wall detection cast at seams.
    const float radius = relative_extent(shape.half_extent.x, n.x, n.y) + 2.f;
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
        w.set_bool(move, "bReachedPreciseLocation", true);
        return;
    }
    const float scale = distance > 0 ? std::min(speed / distance, 1.f / dt) : 0;
    v.x = dx * scale;
    v.y = dy * scale;
    bool failed = v.z < 0 && dz > 0;
    if (v.z < 0 && !failed && distance < speed * dt) {
        // 0x011fd972..0x011fda88 applies the same cylinder check to
        // every PLM_Fall move. Predict first, then compensate gravity.
        const float descent = std::max(v.z, dz / dt);
        const Vec3 end{pos.x + v.x * dt, pos.y + v.y * dt, pos.z + descent * dt};
        SweepHit hit;
        failed = collision_world() &&
                 movement_hit(w, pawn, pos, end, actor_shape(w, pawn).half_extent, 0x26ce, hit);
        if (!failed) v.z = descent - me_pawn_gravity_z(w, pawn) * dt;
    }
    // Even the failure callback sees this last horizontal step.
    w.set_vec(pawn, "Velocity", v);
    w.set_vec(pawn, "Acceleration", {0.f, 0.f, w.get_vec(pawn, "Acceleration").z});
    if (failed) {
        w.set_bool(move, "bUsePreciseLocation", false);
        w.set_bool(move, "bReachedPreciseLocation", false);
        w.set_bool(move, "bDelayRotationAndLocationCallback", false);
        w.event(move, "FailedToReachPreciseLocation");
    }
}

void aim_precise_flight(World& w, Object* pawn, Object* move, float dt, uint8_t mode) {
    const auto pos = w.get_vec(pawn, "Location");
    const auto goal = w.get_vec(move, "PreciseLocation");
    const Vec3 delta{goal.x - pos.x, goal.y - pos.y, mode == 1 ? 0.f : goal.z - pos.z};
    // 0x011fce46..ca tests arrival only on entry. Walk ignores the height
    // of the goal, even when the pawn itself is in PHYS_Flying.
    if (dot3(delta, delta) <= 4.f) {
        w.set_bool(move, "bReachedPreciseLocation", true);
        return;
    }
    const float speed = w.get_float(move, "PreciseLocationSpeed");
    const float vertical = w.get_vec(pawn, "Velocity").z, gravity = me_pawn_gravity_z(w, pawn);
    const auto v = mode == 3 ? me_swing_transfer_velocity(delta, speed, vertical, gravity, dt)
                             : me_vault_velocity(delta, speed, vertical, gravity, dt, mode == 2);
    w.set_vec(pawn, "Acceleration", {});
    w.set_vec(pawn, "Velocity", v);
}

void advance_precise_flight(World& w, Object* pawn, Object* move, float dt) {
    // ATdPawn::CalcVelocity skips the turning term during a precise move.
    // 0x012b3bbb still applies fluid drag and the full 3D speed limit.
    auto* volume = w.get_object(pawn, "PhysicsVolume");
    if (!volume) volume = w.get_object(w.world_info(), "DefaultPhysicsVolume");
    const float friction = volume ? w.get_float(volume, "FluidFriction") : .3f;
    const auto zone = volume ? w.get_vec(volume, "ZoneVelocity") : Vec3{};
    const float drag = 1.f - (.5f * friction) * dt;
    auto v = w.get_vec(pawn, "Velocity");
    const auto a = w.get_vec(pawn, "Acceleration");
    v = {v.x * drag + a.x * dt, v.y * drag + a.y * dt, v.z * drag + a.z * dt};
    const float limit = w.get_float(pawn, "AirSpeed") * me_move_speed_scale(w, pawn, move);
    if (dot3(v, v) > limit * limit) {
        const float k = limit / detmath::sqrt(dot3(v, v));
        v = {v.x * k, v.y * k, v.z * k};
    }
    w.set_vec(pawn, "Velocity", v);
    const auto pos = w.get_vec(pawn, "Location");
    const Vec3 next{pos.x + (v.x + zone.x) * dt, pos.y + (v.y + zone.y) * dt,
                    pos.z + (v.z + zone.z) * dt};
    if (w.get_bool(pawn, "bCollideWorld")) {
        const auto extent = actor_shape(w, pawn).half_extent;
        SweepHit hit;
        if (collision_world()->sweep_cylinder(pos, next, extent.x, extent.z, &hit)) {
            w.set_bool(move, "bUsePreciseLocation", false);
            if (w.get_byte(pawn, "MovementState") == 21) {
                w.set_vec(pawn, "Location", hit.location);
                w.event(move, "HitWall");
            } else w.event(move, "FailedToReachPreciseLocation");
            return;
        }
    }
    w.set_vec(pawn, "Location", next);
    w.set_vec(pawn, "Velocity", {(next.x - pos.x) / dt, (next.y - pos.y) / dt, (next.z - pos.z) / dt});
}

void tick_move_timer(World& w, Object* move, float dt) {
    // TdMove 0x011f2cf0 decrements Timer, zeroes it and dispatches OnMoveTimer
    // when 0 >= left, then reloads and increments MoveActiveTime.
    const float timer = w.get_float(move, "Timer");
    if (timer > 0.f) {
        const float left = timer - dt;
        const bool expired = !(left > 0.f);
        w.set_float(move, "Timer", expired ? 0.f : left);
        if (expired && !w.event(move, "OnMoveTimer")) w.event(move, "OnTimer");
    }
    w.set_float(move, "MoveActiveTime", w.get_float(move, "MoveActiveTime") + dt);
}

void tick_precise(World& w, Object* pawn, Object* move, float dt);

// UTdPhysicsMove::CheckForSoftLandingTrace (PC 0x011f9970).
bool soft_landing_trace(World& w, Object* pawn, Vec3& out_location) {
    if (!pawn || !collision_world()) return false;
    Vec3 acc = w.get_vec(pawn, "Acceleration");
    acc.z = me_pawn_gravity_z(w, pawn);
    const Vec3 vel = w.get_vec(pawn, "Velocity");
    auto* cyl = cylinder_of(w, pawn);
    const float h = cyl ? w.get_float(cyl, "CollisionHeight") : 0.f;
    Vec3 start = w.get_vec(pawn, "Location");
    start.z -= h;
    const Vec3 end{start.x + (vel.x * 2.f + (acc.x * 4.f) * 0.5f),
                   start.y + (vel.y * 2.f + (acc.y * 4.f) * 0.5f),
                   start.z + (vel.z * 2.f + (acc.z * 4.f) * 0.5f)};
    SweepHit hit{};
    if (!pc_local_trace(w, pawn, hit, end, start, {}, 0x24ce)) return false;
    if (!(hit.normal.z > 0.9f)) return false;
    if (!is_soft_landing_hit(w, hit)) return false;
    out_location = hit.location;
    return true;
}

// UTdPhysicsMove::PrePerformPhysics (PC 0x01206df0): runs precisePre first,
// then tests SoftLanding, Falling, and UncontrolledFalling in priority order.
void physics_pre_move(World& w, Object* pawn, Object* move, float dt) {
    tick_precise(w, pawn, move, dt);
    Object* p = w.get_object(move, "PawnOwner");
    if (!p || !w.is_live(p)) return;
    if (w.get_bool(move, "bCheckForSoftLanding") &&
        (w.get_float(move, "SoftLandingZSpeedThreshold") > w.get_vec(p, "Velocity").z) &&
        !w.get_bool(p, "bIsUsingRootRotation")) {
        Vec3 hit_loc{};
        if (soft_landing_trace(w, p, hit_loc)) {
            p = w.get_object(move, "PawnOwner");
            auto* cyl = cylinder_of(w, p);
            const float h = cyl ? w.get_float(cyl, "CollisionHeight") : 0.f;
            if (p && std::fabs(double(hit_loc.z) - double(w.get_vec(p, "Location").z)) > double(h) * 2.0) {
                if (Object* soft = move_at(w, p, 78); soft && apt::is_a(soft, "TdMove_SoftLanding")) {
                    set_move(w, p, 78);
                    return;
                }
            }
        }
    }
    if (w.get_bool(move, "bCheckExitToFalling")) {
        p = w.get_object(move, "PawnOwner");
        if (p && (w.get_float(move, "ExitToFallingZSpeed") > w.get_vec(p, "Velocity").z)) {
            set_move(w, p, 2);
            return;
        }
    }
    if (w.get_bool(move, "bCheckExitToUncontrolledFalling")) {
        p = w.get_object(move, "PawnOwner");
        if (p && ((w.get_float(p, "EnterFallingHeight") - w.get_vec(p, "Location").z) >
                  w.get_float(p, "FallingUncontrolledHeight"))) {
            set_move(w, p, 72);
            return;
        }
    }
}

void barge_abort_check(World& w, Object* move) {
    Object* p = w.get_object(move, "PawnOwner");
    if (p && w.get_byte(p, "MoveActionHint") == 4 &&
        !w.get_bool(move, "bHasDealtDamage") && w.get_bool(move, "bBargeWithHands"))
        w.event(move, "AbortBarge");
}

bool airbarge_point_hit(World& w, Object* pawn, Vec3 center, Vec3 ext) {
    SweepHit hit{};
    if (collision_world() && collision_world()->point_check(center, ext, &hit, true))
        return true;
    ActorLineTrace policy{pawn, ActorTraceTargets::Blocking};
    policy.flags = 0x222c6;
    return actor_trace(w, pawn, center, center, ext, true, &hit, &policy);
}

// UTdMove_AirBarge::PrePerformPhysics (PC 0x01209110..0x012093fd).
void airbarge_pre_move(World& w, Object* pawn, Object* move, float dt) {
    physics_pre_move(w, pawn, move, dt);
    barge_abort_check(w, move);
    // AirBarge continues through boost and PreCollisionVelocity even after AbortBarge.
    const float boost_left = w.get_float(move, "HeightBoostLeft");
    if (boost_left > 0.f) {
        const float dz = (w.get_float(move, "TotalHeightBoost") /
                          w.get_float(move, "HeightBoostDuration")) * dt;
        w.set_float(move, "HeightBoostLeft", boost_left - dz);
        if (Object* p = w.get_object(move, "PawnOwner")) {
            const Vec3 loc = w.get_vec(p, "Location");
            const Vec3 center{loc.x, loc.y, loc.z + 30.f};
            auto* cyl = cylinder_of(w, p);
            const Vec3 ext = cyl ? Vec3{w.get_float(cyl, "CollisionRadius"),
                                        w.get_float(cyl, "CollisionRadius"),
                                        w.get_float(cyl, "CollisionHeight")}
                                 : Vec3{};
            if (!airbarge_point_hit(w, p, center, ext)) {
                move_actor_delta(w, p, {0.f, 0.f, dz});
            } else {
                Vec3 v = w.get_vec(p, "Velocity");
                if (!(0.f >= v.z)) {
                    v.z = 0.f;
                    w.set_vec(p, "Velocity", v);
                }
            }
        }
    }
    const Vec3 pre_vel = w.get_vec(move, "PreCollisionVelocity");
    if (pre_vel.x != 0.f || pre_vel.y != 0.f || pre_vel.z != 0.f) {
        if (Object* p = w.get_object(move, "PawnOwner"))
            w.set_vec(p, "Velocity", {pre_vel.x * 0.5f, pre_vel.y * 0.5f, pre_vel.z * 0.5f});
        w.set_vec(move, "PreCollisionVelocity", {});
    }
}

// UTdMove_RumpSlide::PrePerformPhysics (PC 0x01208d70).
void rumpslide_pre_move(World& w, Object* pawn, Object* move, float dt) {
    physics_pre_move(w, pawn, move, dt);
    Object* p = w.get_object(move, "PawnOwner");
    if (!p || !w.get_bool(p, "bUncontrolledSlide")) return;
    const Vec3 vel = w.get_vec(p, "Velocity");
    const float old_speed = float(std::sqrt((double(vel.y) * double(vel.y) +
                                             double(vel.z) * double(vel.z)) +
                                            double(vel.x) * double(vel.x)));
    const Vec3 n = w.get_vec(p, "UncontrolledSlideNormal");
    const Vec3 side{n.y - n.z * 0.f, n.z * 0.f - n.x, n.x * 0.f - n.y * 0.f};
    const uint8_t hint = w.get_byte(p, "MoveActionHint");
    Vec3 steering{};
    if (hint == 1) {
        steering = side;
    } else if (hint == 2) {
        steering = {-0.f - side.x, -0.f - side.y, -0.f - side.z};
    } else {
        Object* ctrl = w.get_object(p, "Controller");
        if (ctrl && apt::is_a(ctrl, "TdPlayerController")) {
            const float x = -0.f - w.get_float(ctrl, "ActualAccelX");
            const float s = (x == 0.f) ? 0.f : float(double(x) / std::fabs(double(x)));
            steering = {side.x * s, side.y * s, side.z * s};
        }
    }
    const float step = w.get_float(move, "SideControl") * dt;
    const Vec3 v2{vel.x + steering.x * step, vel.y + steering.y * step, vel.z + steering.z * step};
    const float max_slide = w.get_float(move, "MaxSlideSpeed");
    const float speed = (max_slide >= old_speed) ? old_speed : max_slide;
    const Vec3 dir = pc_safe_normal(v2, /*zyx_order=*/true);
    p = w.get_object(move, "PawnOwner");
    if (p) {
        w.set_vec(p, "Velocity", {dir.x * speed, dir.y * speed, dir.z * speed});
        if (!w.get_bool(move, "bTouchedFallHeightVolume"))
            w.set_float(p, "EnterFallingHeight", w.get_vec(p, "Location").z);
    }
}

// UTdMove_EnterCover::PrePerformPhysics (PC 0x011fe0d0).
void enter_cover_pre_move(World& w, Object* pawn, Object* move, float dt) {
    tick_precise(w, pawn, move, dt);
    if (w.get_bool(move, "bPerformedPhysics") && w.get_bool(move, "bCheckFailCondition")) {
        if (Object* p = w.get_object(move, "PawnOwner")) {
            const Vec3 prev = w.get_vec(move, "PreviousLocation");
            const Vec3 cur = w.get_vec(p, "Location");
            const double dx = double(prev.x) - double(cur.x);
            const double dy = double(prev.y) - double(cur.y);
            const double dist_xy = std::sqrt(dx * dx + dy * dy);
            const double thresh = double(w.get_float(move, "PreciseLocationSpeed")) * double(dt) * 0.25;
            if (thresh > dist_xy) w.event(move, "FailedToReachPreciseLocation");
        }
    }
    w.set_bool(move, "bPerformedPhysics", true);
    if (Object* p = w.get_object(move, "PawnOwner"))
        w.set_vec(move, "PreviousLocation", w.get_vec(p, "Location"));
}

// Dispatch UTdMove::PrePerformPhysics (+0x118) by PC vtable class hierarchy.
void pre_physics_move(World& w, Object* pawn, Object* move, float dt) {
    if (apt::is_a(move, "TdMove_Crouch")) {
        // UTdMove_Crouch::PrePerformPhysics (0x011fe160): no parent pre call.
        w.set_bool(pawn, "bCanUnCrouch", test_can_uncrouch_impl(w, move));
        return;
    }
    if (apt::is_a(move, "TdMove_EnterCover")) {
        enter_cover_pre_move(w, pawn, move, dt);
        return;
    }
    if (apt::is_a(move, "TdMove_Falling")) {
        // UTdMove_Falling::PrePerformPhysics (0x012077b0).
        physics_pre_move(w, pawn, move, dt);
        const float air = w.get_float(move, "AirTime") + dt;
        w.set_float(move, "AirTime", air);
        w.set_bool(move, "bStickyAim", air > w.get_float(move, "StickyAimAfterAirTime"));
        return;
    }
    if (apt::is_a(move, "TdMove_AirBarge")) {
        airbarge_pre_move(w, pawn, move, dt);
        return;
    }
    if (apt::is_a(move, "TdMove_Barge")) {
        // UTdMove_Barge::PrePerformPhysics (0x012090d0).
        physics_pre_move(w, pawn, move, dt);
        barge_abort_check(w, move);
        return;
    }
    if (apt::is_a(move, "TdMove_180TurnInAir")) {
        // UTdMove_180TurnInAir::PrePerformPhysics (0x0120c120).
        physics_pre_move(w, pawn, move, dt);
        Object* p = w.get_object(move, "PawnOwner");
        if (p && (w.get_float(move, "MoveActiveTime") > 0.3f) &&
            (0.1f > w.get_float(p, "VelocityMagnitude")))
            set_move(w, p, 20);
        return;
    }
    if (apt::is_a(move, "TdMove_RumpSlide")) {
        rumpslide_pre_move(w, pawn, move, dt);
        return;
    }
    if (apt::is_a(move, "TdPhysicsMove")) {
        physics_pre_move(w, pawn, move, dt);
        return;
    }
    tick_precise(w, pawn, move, dt);
}

void tick_move(World& w, Object* pawn, float dt) {
    if (!pawn || !(dt > 0)) return;
    auto* move = active_move(w, pawn);
    if (!move) return;
    sample_speed(w, pawn, dt);
    if (w.get_byte(pawn, "Physics") == PHYS_Falling) {
        // The script's per-move flags gate the automatic checks. In
        // particular a wall-run jump can catch a ledge before MOVE_Falling
        // while WallClimb180TurnJump suppresses all three during the turn.
        const auto state = w.get_byte(pawn, "MovementState");
        if (state == 14) adjust_grab(w, pawn, move);
        else if (apt::is_a(move, "TdPhysicsMove")) check_auto_moves(w, pawn, move);
        if (state == 1 && w.get_vec(pawn, "Velocity").z < 0)
            request_move(w, pawn, 2);
    }
    const auto state = w.get_byte(pawn, "MovementState");
    // The automatic check (+124) can replace the active movement.
    // The following pre-physics call (+118) uses the replacement.
    if (state == 21) me_tick_climb(w, pawn, active_move(w, pawn), dt);
    if (auto* current = active_move(w, pawn)) {
        pre_physics_move(w, pawn, current, dt);
        if (apt::is_a(current, "TdMove_Crouch")) return;
    }
    if (!w.is_live(pawn) || state != w.get_byte(pawn, "MovementState")) return;
    if (state == 4 || state == 5) advance_wall_run(w, pawn, active_move(w, pawn), dt);
    if (state == 3) advance_shimmy(w, pawn, active_move(w, pawn), dt);
    if (state == 6) advance_wall_climb(w, pawn, active_move(w, pawn), dt);
    if (state == 61) me_advance_coil(w, pawn, active_move(w, pawn), dt);
}

void tick_precise_rotation(World& w, Object* pawn, Object* move, float dt) {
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
    w.set_bool(move, "bReachedPreciseRotation", true);
}

// PC 0x011fdc7e..ddba clears each pair of flags before dispatch. A script
// may set a new goal, stop, or leave flying physics during its callback.
void precise_callbacks(World& w, Object* move) {
    bool ready = false;
    auto reached = [&](const char* use, const char* done, const char* event,
                       const char* other_use, const char* other_done) {
        if (!w.get_bool(move, done)) return;
        w.set_bool(move, use, false);
        w.set_bool(move, done, false);
        w.event(move, event);
        if (w.get_bool(move, other_use) && !w.get_bool(move, other_done)) {
            w.set_bool(move, "bDelayRotationAndLocationCallback", true);
        } else {
            ready = true;
            if (!w.get_bool(move, "bDelayRotationAndLocationCallback"))
                w.event(move, "ReachedPreciseLocationAndRotation");
        }
    };
    reached("bUsePreciseLocation", "bReachedPreciseLocation", "ReachedPreciseLocation",
            "bUsePreciseRotation", "bReachedPreciseRotation");
    reached("bUsePreciseRotation", "bReachedPreciseRotation", "ReachedPreciseRotation",
            "bUsePreciseLocation", "bReachedPreciseLocation");
    if (ready && w.get_bool(move, "bDelayRotationAndLocationCallback")) {
        w.set_bool(move, "bDelayRotationAndLocationCallback", false);
        w.set_bool(move, "bUsePreciseLocation", false);
        w.set_bool(move, "bReachedPreciseLocation", false);
        w.set_bool(move, "bUsePreciseRotation", false);
        w.set_bool(move, "bReachedPreciseRotation", false);
        w.event(move, "ReachedPreciseLocationAndRotation");
    }
}

void tick_precise(World& w, Object* pawn, Object* move, float dt) {
    const bool location = w.get_bool(move, "bUsePreciseLocation");
    bool flight = false;
    if (location && !w.get_bool(move, "bReachedPreciseLocation")) {
        const auto physics = w.get_byte(pawn, "Physics");
        const auto mode = w.get_byte(move, "PreciseLocationInterpMode");
        if (physics == PHYS_Falling) align_falling(w, pawn, move, dt);
        else if (physics == PHYS_Flying && mode <= 3) {
            flight = true;
            aim_precise_flight(w, pawn, move, dt, mode);
        }
    }
    if (!w.is_live(pawn) || move != active_move(w, pawn)) return;
    tick_precise_rotation(w, pawn, move, dt);
    precise_callbacks(w, move);
    // Do not aim twice when ReachedPreciseLocation arms another leg.
    if (flight && w.is_live(pawn) && w.get_byte(pawn, "Physics") == PHYS_Flying &&
        move == active_move(w, pawn) && w.get_bool(move, "bUsePreciseLocation"))
        advance_precise_flight(w, pawn, move, dt);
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
    const auto yaw = w.get_rot(pawn, "Rotation").yaw;
    const float x = UeMath::get().cos_u(yaw), y = UeMath::get().sin_u(yaw);
    const Vec3 end{start.x + distance * x, start.y + distance * y, start.z};
    Lip lip{};
    const uint32_t found = trace_lip(w, pawn, start, end, extent, lip);
    if (found) {
        std::memcpy(location, &lip.edge, sizeof(Vec3));
        std::memcpy(ledge_normal, &lip.up, sizeof(Vec3));
        std::memcpy(move_normal, &lip.normal, sizeof(Vec3));
        w.set_object(pawn, "MovementActor", lip.actor);
    }
    if (result) std::memcpy(result, &found, sizeof found);
}
}  // namespace

// ATdPawn::TickSpecial (0x012bed4d) runs on the live pawn even when
// movement input is locked. Offsets introduced by a change of support
// recover in each mesh's local axes, not along the velocity vector.
static void me_tick_mesh_translation(World& w, Object* pawn, float dt) {
    const float target = w.get_float(pawn, "TargetMeshTranslationZ");
    float step = 100.f * dt;
    const auto state = w.get_byte(pawn, "MovementState");
    if (state == 1 || state == 15) {
        const auto v = w.get_vec(pawn, "Velocity");
        step *= std::min(1.f, .01f * detmath::sqrt(v.x*v.x + v.y*v.y));
    }
    for (const auto* key : {"Mesh1p", "Mesh3p"}) {
        auto* mesh = component(w, pawn, key);
        if (!mesh) continue;
        auto t = w.get_vec(mesh, "Translation");
        const float dz = target - t.z;
        if (std::abs(t.x) <= .0001f && std::abs(t.y) <= .0001f && std::abs(dz) <= .0001f) continue;
        if (std::abs(t.x) > .0001f) t.x -= std::clamp(t.x, -step, step);
        if (std::abs(t.y) > .0001f) t.y -= std::clamp(t.y, -step, step);
        if (std::abs(dz) > .0001f) {
            const float vertical = std::max(1.f, std::abs(dz) * dt * 10.f);
            t.z += std::clamp(dz, -vertical, vertical);
        }
        w.set_vec(mesh, "Translation", t);
    }
}

void me_tick_bot_move(World& w, Object* pawn, float dt) {
    if (!(dt > 0) || !apt::is_a(pawn, "TdBotPawn")) return;
    if (auto* move = active_move(w, pawn)) {
        // HandlePlayerUnableToMove can put the alignment leg on the
        // partner. Process both channels in the same order as the player.
        if (apt::is_a(move, "TdMove_EnterCover")) enter_cover_pre_move(w, pawn, move, dt);
        else tick_precise(w, pawn, move, dt);
        if (!w.is_live(pawn) || move != active_move(w, pawn)) return;
        if (w.get_byte(pawn, "MovementState") == 45) sp01::tick_bot_turn(w, pawn, move, dt);
    }
}

static void finish_balance(World& w, Object* pawn, Object* move, float dt);

// Dispatch UTdMove::PostPerformPhysics (+0x11c) by PC vtable class hierarchy.
static void post_physics_move(World& w, Object* pawn, Object* move, float dt) {
    if (apt::is_a(move, "TdMove_Landing")) {
        // UTdMove_Landing::PostPerformPhysics (0x011f7970): updates scalar wave
        // parameter BEFORE MoveActiveTime increment, then runs post(dt).
        if (Object* mat = w.get_object(move, "SoftLandingMaterialInstance")) {
            const float x = 1.f - w.get_float(move, "MoveActiveTime");
            const float val = (x >= 0.f) ? x : 0.f;
            const Name param = names().make("FXM_SoftlandingWaves_01");
            w.event_parms(
                mat, "SetScalarParameterValue",
                [&](Function* fn, uint8_t* args) {
                    if (auto* pn = fn->find_prop(names().make("ParameterName")))
                        std::memcpy(args + pn->offset, &param, sizeof param);
                    if (auto* pv = fn->find_prop(names().make("Value")))
                        std::memcpy(args + pv->offset, &val, sizeof val);
                },
                {}, /*native_buffer=*/true);
        }
        tick_move_timer(w, move, dt);
        return;
    }
    if (apt::is_a(move, "TdMove_Falling")) {
        // UTdMove_Falling::PostPerformPhysics (0x011f7750): post(dt) first,
        // then 0.4s predictive 0x20df ray when horizontal speed > 10.
        tick_move_timer(w, move, dt);
        if (!w.is_live(pawn) || w.get_bool(move, "bCloseToGround")) return;
        Object* p = w.get_object(move, "PawnOwner");
        if (!p) return;
        const Vec3 vel = w.get_vec(p, "Velocity");
        const double speed2d = std::sqrt(double(vel.x) * double(vel.x) +
                                         double(vel.y) * double(vel.y));
        if (!(speed2d > 10.0)) return;
        auto* cyl = cylinder_of(w, p);
        const float h = cyl ? w.get_float(cyl, "CollisionHeight") : 0.f;
        Vec3 s = w.get_vec(p, "Location");
        s.z -= h;
        const Vec3 end{s.x + vel.x * 0.4f, s.y + vel.y * 0.4f, s.z + vel.z * 0.4f};
        SweepHit hit{};
        const bool hit_found = collision_world() && movement_hit(w, p, s, end, {}, 0x20df, hit);
        w.set_bool(move, "bCloseToGround", hit_found);
        if (hit_found) w.event(move, "CloseToGround");
        return;
    }
    if (apt::is_a(move, "TdMove_RumpSlide")) {
        // UTdMove_RumpSlide::PostPerformPhysics (0x011fa1c0): tracks TimeFalling,
        // probes 150uu down via block() if > 0.1s, then always runs post(dt).
        if (Object* p = w.get_object(move, "PawnOwner")) {
            if (w.get_bool(p, "bUncontrolledSlide")) {
                w.set_float(move, "TimeFalling", 0.f);
            } else {
                const float tf = w.get_float(move, "TimeFalling") + dt;
                w.set_float(move, "TimeFalling", tf);
            }
            if (w.get_float(move, "TimeFalling") > 0.1f) {
                const Vec3 loc = w.get_vec(p, "Location");
                const bool hit = me_movement_trace_for_blocking(
                    w, move, p, {loc.x, loc.y, loc.z - 150.f}, loc, {2.f, 2.f, 2.f}, nullptr, false);
                if (hit) w.set_float(move, "TimeFalling", 0.f);
                else set_move(w, p, 2);
            }
        }
        tick_move_timer(w, move, dt);
        return;
    }
    const auto state = w.get_byte(pawn, "MovementState");
    tick_move_timer(w, move, dt);
    if (!w.is_live(pawn)) return;
    if (state == 60) me_finish_swing(w, move);
    if (state == 29) finish_balance(w, pawn, move, dt);
}

void me_tick_pawn_special(World& w, Object* pawn, float dt) {
    if (!(dt > 0.f) || !apt::is_a(pawn, "TdPawn")) return;
    me_tick_mesh_translation(w, pawn, dt);
    // ATdPawn::TickSpecial, 0x012bed52. Each exclusion lasts through
    // the physics step in which its remaining time runs out.
    for (auto* key : {"EvadeTimer", "bIllegalLedgeTimer"}) {
        const float left = w.get_float(pawn, key);
        if (left > 0.f) w.set_float(pawn, key, std::max(0.f, left - dt));
    }
    // Read the active move again after physics and owner timers. Its +11c
    // advances the timer/age even for a newly landed or mounted move.
    if (auto* move = active_move(w, pawn)) post_physics_move(w, pawn, move, dt);
    if (!w.is_live(pawn) || !apt::is_a(pawn, "TdPlayerPawn")) return;
    tick_me_melee(w, pawn);
    if (!w.is_live(pawn)) return;
    // ATdPlayerPawn 0x012c466f resets a timed modifier only below zero.
    const float left = w.get_float(pawn, "GravityModifierTimer");
    if (left > 0.f) {
        w.set_float(pawn, "GravityModifierTimer", left - dt);
        if (left < dt) w.set_float(pawn, "GravityModifier", 1.f);
    }
}

void me_walk_off_ledge(World& w, Object* pawn) {
    // GOG 0x012c06dd..0x012c085a switches the player to Falling before
    // ProcessMove can handle L. Only TdBotPawn gets a separate drop test.
    // A get-up roll can lose support too. End LayOnGround immediately so
    // its OnCustomAnimEnd cannot return to Walking and reset a real fall.
    const auto state = w.get_byte(pawn, "MovementState");
    if ((state == 1 || state == 26) && pawn->is_a(w.linker().find_class("TdGame.TdPlayerPawn")))
        set_move(w, pawn, 2);
}

float me_pawn_gravity_z(World& w, Object* pawn) {
    // ATdPawn::GetGravityZ (GOG 0x012b0e90) multiplies the actor/volume
    // gravity by TdPawn.GravityModifier (+0x4e8, default 1).
    return actor_gravity_z(w, pawn) * w.get_float(pawn, "GravityModifier");
}

float me_slide_friction(World& w, Object* pawn) {
    auto* move = active_move(w, pawn);
    return move ? w.get_float(move, "FrictionModifier") : 1.f;
}

Vec3 me_vault_velocity(Vec3 d, float speed, float vertical, float gravity, float dt, bool arc) {
    if (!(dt > 0 && speed > 0)) return {};
    // 0x011fcee3 caps full 3D speed; 0x011fd24c instead caps XY and
    // solves for vertical acceleration over the remaining horizontal time.
    const float distance = detmath::sqrt(d.x * d.x + d.y * d.y + (arc ? 0.f : d.z * d.z));
    const float time = std::max(dt, distance / speed);
    Vec3 v{d.x / time, d.y / time, d.z / time};
    if (arc) {
        if (d.z >= 0)
            v.z = std::min(d.z / dt, distance > 0.f ? 2.f * d.z / time : 640.f);
        else {
            // PLM_Jump solves the acceleration even on the final XY
            // step. Only a strictly vertical drop uses gravity.
            const float acceleration = distance > 0.f
                ? 2.f * (d.z - vertical * time) / (time * time) : -std::fabs(gravity);
            v.z = std::max(d.z / dt, vertical + acceleration * dt);
        }
    }
    return v;
}

MeParkourInput::MeParkourInput(Linker& linker) {
    auto* type = linker.find_class("Engine.AnimSequence");
    if (!type) throw std::runtime_error("missing AnimSequence");
    const Name retain[]{names().make("StandTurn180Right"), names().make("RunTurn180"),
                        names().make("JumpTurnFly"), names().make("wallrunvertical180turn"),
                        names().make("LadderEnterTop"), names().make("LadderExitTopLeftHand"),
                        names().make("LadderExitTopRightHand"), names().make("PipeExitTopLeftHand"),
                        names().make("PipeExitTopRightHand"),
                        names().make("walkbalancefalloffleft"), names().make("walkbalancefalloffright"),
                        names().make("Swing180"),
                        names().make("HangCornerOutSideLeft"), names().make("HangCornerOutSideRight"),
                        names().make("HangFreeCornerOutSideLeft"), names().make("HangFreeCornerOutSideRight"),
                        names().make("fallinglandroll"), names().make("landingroll"),
                        names().make("HangHeaveUp"), names().make("HangFreeHeaveUp"),
                        names().make("HangFoldedHeaveUp"), names().make("HangHeaveUpToCrouch"),
                        names().make("HangFreeHeaveUpToCrouch"), names().make("HangHeaveOver"),
                        names().make("HangFreeHeaveOver")};
    // Taking a weapon switches both meshes to animation sets outside the
    // unarmed pawn defaults. Keep the snatch and equip clips before release:
    // OnCustomAnimEnd must fire to leave MOVE_Disarm and equip the weapon.
    const Name disarm[]{names().make("SnatchBack"), names().make("SnatchFwd"),
                        names().make("SnatchFwd2"), names().make("SnatchFwd3"),
                        names().make("unholster"), names().make("standready"), names().make("runfwdready"),
                        names().make("throwaway")};
    std::vector<Object*> weapon_clips;
    auto* p = type->find_prop(names().make("SequenceName"));
    if (!p || p->pk != PropKind::Name) throw std::runtime_error("missing SequenceName");
    for (auto* o : linker.objects()) {
        if (!o || !o->props || !o->is_a(type)) continue;
        Name name;
        std::memcpy(&name, o->props + p->offset, sizeof name);
        if (o->outer && std::find(std::begin(disarm), std::end(disarm), name) != std::end(disarm)) {
            const auto set = names().str(o->outer->name);
            if (set.rfind("AS_C1P_", 0) == 0 || set.rfind("AS_F3P_", 0) == 0)
                weapon_clips.push_back(o);
        }
        if (std::find(std::begin(retain), std::end(retain), name) == std::end(retain)) continue;
        AnimSequence seq;
        std::string why;
        if (!load_anim_sequence(o, &seq, &why) || seq.tracks.empty() || seq.tracks[0].rot.empty())
            throw std::runtime_error("cannot read parkour root: " + why);
        roots_.emplace(o, Clip{std::move(seq.tracks[0]), seq.length});
    }
    animtree_retain_native_assets(linker, weapon_clips, "TdMove_Disarm", true);
}

void MeParkourInput::apply_root_motion(World& w, Object* pawn) {
    const auto state = w.get_byte(pawn, "MovementState");
    const bool turning = (state == 24 || state == 25 || state == 50 || state == 60) &&
                         w.get_bool(pawn, "bIsUsingRootRotation");
    auto* mesh = component(w, pawn, "Mesh");
    const bool ladder = state == 21 || state == 22;
    const bool balance_fall = state == 29 && w.get_bool(active_move(w, pawn), "bHasFallen");
    const bool corner = state == 3 && w.get_byte(active_move(w, pawn), "CurrentShimmyMove") == 2;
    if (!turning && !((state == 10 || state == 91 || ladder || corner || balance_fall) &&
                      mesh && w.get_byte(mesh, "RootMotionMode") == 3)) {
        last_clip_ = nullptr;
        return;
    }
    auto* move = active_move(w, pawn);
    auto* node = w.get_object(move, "CurrentCustomAnimNode");
    // StartShimmyAroundCorner sets root motion before its timer replaces
    // the previous strafe. Only integrate the pending corner sequence.
    if (!node || (corner && w.get_name(node, "AnimSeqName") != w.get_name(move, "PendingShimmyCornerAnimation")) ||
        (state == 25 && w.get_name(node, "AnimSeqName") != names().make("JumpTurnFly")) ||
        (state == 50 && w.get_name(node, "AnimSeqName") != names().make("wallrunvertical180turn"))) {
        last_clip_ = nullptr;
        return;
    }
    auto* tree = animtree_runtime_for_object(w, node);
    auto* clip = tree ? tree->find_sequence(w.get_name(node, "AnimSeqName")) : nullptr;
    const auto it = roots_.find(clip);
    if (it == roots_.end()) throw std::runtime_error("no retained root for " + names().str(w.get_name(node, "AnimSeqName")));
    const auto& anim = it->second;
    const float time = w.get_float(node, "CurrentTime");
    Vec3 from{}, to{};
    Quat q0{}, q1{};
    const float start = last_clip_ == clip && last_time_ <= time ? last_time_ : 0.f;
    sample_track(anim.root, start, anim.length, false, &from, &q0, AnimBasis::PcRoot);
    sample_track(anim.root, time, anim.length, false, &to, &q1, AnimBasis::PcRoot);
    last_clip_ = clip;
    last_time_ = time;
    auto root_yaw = [](Quat q) { return ue_round(detmath::atan2(-q.y, q.w) * (65536.f / 3.1415926535897932f)); };
    if (!turning) {
        // The shared pose graph can already consume RMM_Accel. Only supply
        // the missing slot delta, in the PC rig's (+Z forward, -Y up) axes.
        const auto v = w.get_vec(mesh, "RootMotionVelocity");
        if (balance_fall && !w.get_bool(node, "bPlaying") && w.get_bool(node, "bCauseActorCeaseRelevant"))
            w.event(node, "OnCeaseRelevant");  // TdMove_Balance schedules GoIntoFalling.
        if ((state == 91 || balance_fall) && (v.x || v.y || v.z)) return;
        // LadderEnterTop's translation stays in its starting frame as the
        // root turns the pawn through 180 degrees to face the ladder.
        auto yaw = state == 22 ? w.get_rot(w.get_object(move, "Ladder"), "Rotation").yaw + 32768
                               : w.get_rot(pawn, "Rotation").yaw;
        // Corner clips translate in the original facing frame, with +X
        // towards the left. Remove the rotation already applied to the pawn.
        if (corner) yaw -= root_yaw(q0);
        const float x = UeMath::get().cos_u(yaw), y = UeMath::get().sin_u(yaw);
        // The fall clips use Faith's mesh RotOrigin (0,-16384,16384): +X is left.
        const float forward = to.z - from.z, right = (corner || balance_fall) ? from.x - to.x : to.x - from.x;
        const Vec3 delta{x*forward - y*right, y*forward + x*right, state == 91 ? 0.f : from.y - to.y};
        const auto pos = w.get_vec(pawn, "Location");
        Vec3 end{pos.x + delta.x, pos.y + delta.y, pos.z + delta.z};
        if (w.get_bool(pawn, "bCollideWorld")) {
            auto extent = actor_shape(w, pawn).half_extent;
            const auto filter = blocking_volume_trace_filter(pawn);
            LineTraceQuery query{};
            query.filter = &filter;
            SweepHit hit;
            if (collision_world()->sweep_cylinder(pos, end, extent.x, extent.z, &hit, &delta, &query))
                end = hit.location;
        }
        w.set_vec(pawn, "Location", end);
        // The PC top exit changes to Walking through the sequence's
        // OnCeaseRelevant -> TdPawn -> TdMove_Climb callback.
        if (state == 21 && !w.get_bool(node, "bPlaying"))
            w.event(node, "OnCeaseRelevant");
        if ((!corner && state != 22) || !w.get_bool(pawn, "bIsUsingRootRotation")) return;
    }
    // The PC turn clips use the authored root's Y axis. Integrate the
    // sampled delta only while UseRootRotation is enabled by the script.
    const int delta = signed_yaw(root_yaw(q1) - root_yaw(q0));
    for (auto* actor : {pawn, w.get_object(pawn, "Controller")}) {
        if (!actor) continue;
        auto r = w.get_rot(actor, "Rotation");
        r.yaw = signed_yaw(r.yaw + delta);
        w.set_rot(actor, "Rotation", r);
    }
    // The slot player dispatches OnAnimEnd. The pawn's separate root-motion
    // callback also checks the active mesh and sequence before reversing grip.
    if ((state == 60 || state == 25) && !w.get_bool(node, "bPlaying"))
        w.call_with_object(pawn, names().make("OnCeaseRelevantRootMotion"), node, "OnCeaseRelevantRootMotion");
}

namespace {
// WalkThrough.IsTouchingCheckpoint iterates TouchingActors again when the
// move changes. Sending Touch alone loses the contact during the approach.
void set_checkpoint_touch(World& w, Object* actor, Object* other, bool inside) {
    auto* p = w.prop_of(actor, "Touching");
    auto* inner = p && p->pk == PropKind::Array ? prop_inner(p) : nullptr;
    if (!inner || inner->pk != PropKind::Object || prop_element_stride(inner) != sizeof(Object*))
        throw VmError{"unexpected Actor.Touching ABI"};
    ScriptArray a;
    std::memcpy(&a, actor->props + p->offset, sizeof a);
    auto** entries = static_cast<Object**>(a.data);
    int index = 0;
    while (index < a.num && entries[index] != other) ++index;
    if (inside == (index < a.num)) return;
    if (inside) {
        array_resize(a, a.num + 1, sizeof(Object*));
        static_cast<Object**>(a.data)[index] = other;
    } else {
        std::move(entries + index + 1, entries + a.num, entries + index);
        array_resize(a, a.num - 1, sizeof(Object*));
    }
    std::memcpy(actor->props + p->offset, &a, sizeof a);
}
}  // namespace

void MeParkourInput::check_checkpoints(MeWorld& session, Object* pawn) {
    auto& w = session.world;
    auto* game = w.get_object(w.world_info(), "Game");
    const auto challenge = w.get_byte(game, "ActiveMovementChallenge");
    if (challenge != challenge_ || pawn != checkpoint_pawn_) {
        for (const auto& cp : checkpoints_) {
            if (!cp.inside) continue;
            if (w.is_live(checkpoint_pawn_)) set_checkpoint_touch(w, checkpoint_pawn_, cp.volume, false);
            if (w.is_live(cp.volume)) set_checkpoint_touch(w, cp.volume, checkpoint_pawn_, false);
        }
        checkpoints_.clear();
        checkpoint_pawn_ = pawn;
        challenge_ = challenge;
        auto* cp = w.linker().find_class("TdGame.TdTutorialCheckpoint");
        if (!cp || !challenge) return;
        size_t cursor = 0;
        while (auto* a = w.next_actor_of_class(cp, &cursor)) {
            if (!w.get_bool(a, "bActive")) continue;
            auto* volume = w.get_object(a, "TouchVolume");
            if (!volume) continue;
            const bool primitive = actor_shape(w, volume).valid();
            auto* brush = primitive ? nullptr : component(w, volume, "BrushComponent");
            if ((primitive || brush) && std::none_of(checkpoints_.begin(), checkpoints_.end(),
                                      [&](const auto& c) { return c.volume == volume; }))
                checkpoints_.push_back({volume, brush, false});
        }
    }
    if (checkpoints_.empty()) return;
    const auto body = actor_shape(w, pawn);
    if (!body.valid()) return;
    const auto pos = body.location;
    const bool dropping = w.get_byte(pawn, "MovementState") == 2 && w.get_byte(pawn, "OldMovementState") == 3;
    for (auto& cp : checkpoints_) {
        if (!w.is_live(cp.volume)) continue;
        if (!cp.brush) {
            // The shared touch pass owns these primitives. WalkThrough checks
            // the ledge on landing, after that pass has ended the touch.
            // Retain the last overlap for one tick after release, and only
            // for the script's TouchingActors query. Never resend Touch.
            if (!dropping && !cp.inside) {
                cp.release_contact = false;
                continue;
            }
            const bool touching = volume_encompasses(w, cp.volume, pawn);
            const bool keep = dropping && cp.release_contact && !touching;
            if (keep != cp.inside && !touching) set_checkpoint_touch(w, pawn, cp.volume, keep);
            cp.release_contact = dropping && touching;
            cp.inside = keep;
            continue;
        }
        // A surface contact also counts when the cylinder centre is outside.
        // A cylinder wholly inside a closed SP00 brush intersects no triangle.
        const bool inside = session.volumes.trace(pos, pos, body.half_extent, cp.brush).hit ||
            (session.volumes.trace(pos, {pos.x,pos.y,pos.z+32768}, {}, cp.brush).hit &&
             session.volumes.trace(pos, {pos.x,pos.y,pos.z-32768}, {}, cp.brush).hit);
        if (inside == cp.inside) continue;
        cp.inside = inside;
        set_checkpoint_touch(w, pawn, cp.volume, inside);
        set_checkpoint_touch(w, cp.volume, pawn, inside);
        // TdCheckpointVolume.Touch notifies its registered listeners. The game
        // checks order and completion criteria, not the movement layer.
        w.event_parms(cp.volume, inside ? "Touch" : "UnTouch", [&](Function* fn, uint8_t* args) {
            auto* other = fn->find_prop(names().make("Other"));
            if (!other || other->pk != PropKind::Object) throw VmError{"unexpected checkpoint Touch ABI"};
            std::memcpy(args + other->offset, &pawn, sizeof pawn);
        });
        if (!w.is_live(pawn) || w.get_byte(game, "ActiveMovementChallenge") != challenge) break;
    }
}

namespace {
// GOG 0x012a9740 searches both sides of the hint. The projected point
// extends past the end samples even though the segment parameter saturates.
// Clamping the point here pulls a departing pawn back into the brush.
float ledge_projection(const Spline& path, Vec3 pos, Vec3& point) {
    auto distance2 = [&](int i) {
        const auto p = path.points[i];
        const float x = p.x-pos.x, y = p.y-pos.y, z = p.z-pos.z;
        return x*x + y*y + z*z;
    };
    int nearest = 0;
    float best = distance2(0);
    for (int i = 1; i < path.count; ++i) {
        const float d = distance2(i);
        if (d < best) { best = d; nearest = i; }
    }
    if (!nearest || (nearest+1 < path.count && distance2(nearest+1) < distance2(nearest-1)))
        ++nearest;
    const auto a = path.points[nearest-1], b = path.points[nearest];
    const float x = b.x-a.x, y = b.y-a.y, z = b.z-a.z;
    const float len2 = x*x + y*y + z*z;
    const float t = len2 > 0 ? ((pos.x-a.x)*x + (pos.y-a.y)*y + (pos.z-a.z)*z) / len2 : 0.f;
    point = {a.x + t*x, a.y + t*y, pos.z};
    return float(nearest-1) + std::min(std::fabs(t), 1.f);
}

// TdMove_LedgeWalk pre-physics, GOG 0x0120a530. PlayerLedgeWalking
// delivers the shimmy actions to HandleMoveAction, including neutral.
void advance_ledgewalk(World& w, Object* pawn, Object* move, Object* volume,
                       Vec3 pos, Vec3 extent, float dt) {
    const Spline path(w, volume);
    Vec3 point;
    const float param = ledge_projection(path, pos, point);
    w.set_float(move, "CurrentParamOnCurve", param);
    const auto d = slope(w, volume, param / path.count);
    const float length = detmath::sqrt(d.x*d.x + d.y*d.y);
    if (!(length > 0)) return;
    const auto floor = w.get_vec(volume, "FloorNormal"), wall = w.get_vec(volume, "WallNormal");
    const Vec3 across{d.y*floor.z - d.z*floor.y, d.z*floor.x - d.x*floor.z, d.x*floor.y - d.y*floor.x};
    const float side = across.x*wall.x + across.y*wall.y + across.z*wall.z < 0 ? -1.f : 1.f;
    const float normal = detmath::sqrt(across.x*across.x + across.y*across.y);
    if (!(normal > 0)) return;
    const float face[]{side*across.x/normal, side*across.y/normal, 0};
    if (!w.get_bool(move, "bUsePreciseRotation")) {
        int32_t angles[3];
        vector_to_rot(face, angles);
        w.set_rot(pawn, "Rotation", {0, angles[1], 0});
        w.set_rot(pawn, "DesiredRotation", {0, angles[1], 0});
    }
    const float speed = w.get_float(move, "StrafeSpeed") / length;
    const Vec3 v{speed*d.x, speed*d.y, 0};
    w.set_float(move, "StrafeFactor", face[0]*v.y - face[1]*v.x);
    // phys_walking adds Acceleration * dt before sweeping the cylinder.
    w.set_vec(pawn, "Velocity", {v.x - v.x*dt, v.y - v.y*dt, 0});
    w.set_vec(pawn, "Acceleration", v);
    // Correct only the lateral offset. Once aligned, even a nonzero
    // sub-ulp correction can round back to the same world location.
    const float pull = 10.f*dt;
    const Vec3 delta{(point.x-pos.x)*pull, (point.y-pos.y)*pull, 0};
    Vec3 end{pos.x + delta.x, pos.y + delta.y, pos.z};
    if (end.x == pos.x && end.y == pos.y) return;
    const auto filter = blocking_volume_trace_filter(pawn);
    LineTraceQuery query{};
    query.filter = &filter;
    SweepHit hit;
    if (collision_world()->sweep_cylinder(pos, end, extent.x, extent.z, &hit, &delta, &query))
        end = hit.location;
    w.set_vec(pawn, "Location", end);
}
}  // namespace

namespace {
// TdMove_Balance pre-physics, GOG 0x0120a280. PlayerBalanceWalk has
// already encoded the stick in the transverse part of Acceleration.
void update_balance(World& w, Object* pawn, Object* move, float speed, float dt) {
    auto* controller = w.get_object(pawn, "Controller");
    if (!controller || w.get_bool(move, "bHasFallen")) return;
    const auto rot = w.get_rot(pawn, "Rotation");
    float forward[3];
    rot_to_vector(rot.pitch, rot.yaw, forward);
    const auto a = w.get_vec(pawn, "Acceleration");
    const float control = std::clamp(forward[1]*a.x - forward[0]*a.y, -1.f, 1.f);
    const int yaw = signed_yaw(w.get_rot(controller, "Rotation").yaw - rot.yaw);
    const float camera = std::clamp(yaw / 8192.f, -1.f, 1.f);
    const float scale = 1.f + w.get_float(move, "SpeedInfluence") * std::min(speed / 300.f, 1.f);
    const float old = w.get_float(move, "BalanceFactor");
    const float force = w.get_float(move, "CameraInfluence") * camera +
                        w.get_float(move, "GravityInfluence") * detmath::sin(old * 1.570796327f) +
                        w.get_float(move, "ControlInfluence") * control + w.get_float(move, "ExternalForce");
    const float balance = std::clamp(old + force * scale * dt, -1.f, 1.f);
    w.set_float(move, "BalanceFactor", balance);
    if (w.get_bool(move, "bIsInDangerMode")) {
        const float elapsed = w.get_float(move, "CounterTimer") + dt;
        w.set_float(move, "CounterTimer", elapsed);
        if (elapsed > w.get_float(move, "TimeToCounter")) {
            w.event(move, "Falloff");
            return;
        }
        if (std::fabs(balance) <= .9f) w.set_bool(move, "bIsInDangerMode", false);
    } else if (std::fabs(balance) >= 1.f) {
        w.set_float(move, "CounterTimer", 0.f);
        w.set_bool(move, "bIsInDangerMode", true);
    }
}

// GOG 0x011fa570 turns along the spline and sweeps back towards
// its centre in proportion to walking speed, without changing Z.
void advance_balance(World& w, Object* pawn, Object* move, Object* volume, Vec3 point,
                     float param, int count, Vec3 pos, Vec3 extent, float dt) {
    const auto v = w.get_vec(pawn, "Velocity");
    const float speed = detmath::sqrt(v.x*v.x + v.y*v.y);
    if (w.get_bool(move, "bHasFallen")) return;
    w.set_float(move, "CurrentParamOnCurve", param);
    if (!w.get_bool(move, "bUsePreciseRotation")) {
        const auto d = slope(w, volume, param / count);
        const float sign = w.get_bool(move, "bIsFacingForward") ? 1.f : -1.f;
        const float direction[]{sign*d.x, sign*d.y, 0.f};
        int32_t angles[3];
        vector_to_rot(direction, angles);
        w.set_rot(pawn, "Rotation", {0, angles[1], 0});
        w.set_rot(pawn, "DesiredRotation", {0, angles[1], 0});
    }
    const float max_speed = w.get_float(pawn, "GroundSpeed") * w.get_float(move, "SpeedModifier");
    if (max_speed > 0 && speed > max_speed)
        w.set_vec(pawn, "Velocity", {v.x*max_speed/speed, v.y*max_speed/speed, v.z});
    const float pull = 10.f * dt * (speed / 300.f);
    const Vec3 delta{(point.x-pos.x)*pull, (point.y-pos.y)*pull, 0};
    Vec3 end{pos.x + delta.x, pos.y + delta.y, pos.z};
    if (end.x == pos.x && end.y == pos.y) return;
    const auto filter = blocking_volume_trace_filter(pawn);
    LineTraceQuery query{};
    query.filter = &filter;
    SweepHit hit;
    if (collision_world()->sweep_cylinder(pos, end, extent.x, extent.z, &hit, &delta, &query))
        end = hit.location;
    w.set_vec(pawn, "Location", end);
}
}  // namespace

static void finish_balance(World& w, Object* pawn, Object* move, float dt) {
    // +11c (0x011fa570) projects the actual end of the walking step.
    auto* volume = w.get_object(move, "Volume");
    if (!w.is_live(volume)) return;
    const Spline beam(w, volume);
    auto body = actor_shape(w, pawn);
    Vec3 point;
    const float t = me_closest_spline_point(beam.points, beam.count, body.location, point);
    advance_balance(w, pawn, move, volume, point, t, beam.count, body.location, body.half_extent, dt);
}

// The selected PhysicsVolume calls PawnEnteredVolume and PawnLeavingVolume.
// TdPawn.Tick invokes PawnUpdate for a latent volume. Each script checks
// CanDoMove and supplies the volume to the move, including a consumed grip.
static void fly_zipline(World& w, Object* pawn, Vec3 pos, Vec3 extent,
                        const MeZiplineStep& step, float dt) {
    auto* region = w.get_object(pawn, "PhysicsVolume");
    if (!region) region = w.get_object(w.world_info(), "DefaultPhysicsVolume");
    const float friction = region ? w.get_float(region, "FluidFriction") : .3f;
    const auto v = me_zipline_flight(step, dt, friction, w.get_float(pawn, "AirSpeed") *
                                     me_move_speed_scale(w, pawn, active_move(w, pawn)));
    const auto zone = region ? w.get_vec(region, "ZoneVelocity") : Vec3{};
    const Vec3 delta{(v.x + zone.x)*dt, (v.y + zone.y)*dt, (v.z + zone.z)*dt};
    SweepHit hit;
    const Vec3 end{pos.x + delta.x, pos.y + delta.y, pos.z + delta.z};
    const auto filter = blocking_volume_trace_filter(pawn);
    LineTraceQuery query{};
    query.filter = &filter;
    if (step.on_cable && w.get_bool(pawn, "bCollideWorld") &&
        collision_world()->sweep_cylinder(pos, end, extent.x, extent.z, &hit, &delta, &query)) {
        w.set_vec(pawn, "Location", hit.location);
        w.set_vec(pawn, "Velocity", v);
        w.event_parms(pawn, "HitWall", [&](Function* fn, uint8_t* args) {
            auto* normal = fn->find_prop(names().make("HitNormal"));
            auto* wall = fn->find_prop(names().make("Wall"));
            auto* comp = fn->find_prop(names().make("WallComp"));
            if (normal && normal->size() == sizeof(Vec3)) std::memcpy(args + normal->offset, &hit.normal, sizeof(Vec3));
            if (wall && wall->pk == PropKind::Object) std::memcpy(args + wall->offset, &hit.actor, sizeof hit.actor);
            if (comp && comp->pk == PropKind::Object) std::memcpy(args + comp->offset, &hit.component, sizeof hit.component);
        });
        return;
    }
    w.set_vec(pawn, "Location", end);
    w.set_vec(pawn, "Velocity", {(end.x-pos.x)/dt, (end.y-pos.y)/dt, (end.z-pos.z)/dt});
}

static void advance_traversal(World& w, Object* pawn, float dt) {
    const auto state = w.get_byte(pawn, "MovementState");
    if (state != 60 && state != 30 && state != 29 && state != 28) return;
    auto* move = active_move(w, pawn);
    if (!move) return;
    const auto body = actor_shape(w, pawn);
    if (state == 60) {
        me_advance_swing(w, pawn, body, move, dt);
        return;
    }
    const auto pos = w.get_vec(pawn, "Location");
    const auto extent = body.half_extent;
    auto* volume = w.get_object(move, state == 28 ? "ZipLine" : "Volume");
    if (!w.is_live(volume)) {
        set_move(w, pawn, w.get_byte(pawn, "Physics") == PHYS_Walking ? 1 : 2);
        return;
    }
    if (state == 30) {
        // The script keeps Volume for the 0.2 s exit timer.
        advance_ledgewalk(w, pawn, move, volume, pos, extent, dt);
        return;
    }
    const auto vel = w.get_vec(pawn, "Velocity");
    if (state == 29) {
        update_balance(w, pawn, move, detmath::sqrt(vel.x*vel.x + vel.y*vel.y), dt);
        return;
    }
    const Spline zip(w, volume);
    const auto offset = w.get_vec(move, "HangOffset");
    const Vec3 hands{pos.x, pos.y, pos.z - offset.z};
    Vec3 cable;
    const int hint = int(w.get_float(move, "CurrentParamOnCurve"));
    const float t = me_closest_spline_point(zip.points, zip.count, hands, cable, hint);
    w.set_float(move, "CurrentParamOnCurve", t);
    auto step = me_zipline_step(zip.points, zip.count, t, hands, vel, dt, me_pawn_gravity_z(w, pawn),
                                w.get_float(move, "MinZipVelocity"), w.get_float(move, "MinZipAcceleration"));
    if (!step.on_cable) {
        set_move(w, pawn, 2);
        return;
    }

    // The animation anticipates an impact, then the script takes over
    // near the post. Its release timer must not restart on every contact.
    const auto status = w.get_byte(move, "ZipLineStatus");
    const Vec3 from{hands.x, hands.y, hands.z - 40.f};
    auto ahead = [&](float distance) {
        const auto d = step.direction;
        return Vec3{from.x + distance*d.x, from.y + distance*d.y, from.z + distance*d.z};
    };
    SweepHit hit;
    const float reach = status == 0 ? 600.f : status == 1 ? 20.f : 2.f;
    // The forward box tests simple bodies. Detail triangles belonging to
    // the cable itself can overlap the hands for the entire descent.
    if (movement_hit(w, pawn, from, ahead(reach), {extent.x, extent.y, .5f*extent.z}, 0x26ce, hit, true)) {
        if (status == 0) w.event(move, "PrepareForForwardImpact");
        else if (status == 1) w.event(move, "PlayForwardImpact");
        else step = {};
    }
    // Even the short probes use the full camera look-ahead distance.
    w.set_vec(move, "CurrentLookAtPoint", ahead(600.f));
    w.set_vec(pawn, "Acceleration", step.acceleration);
    fly_zipline(w, pawn, pos, extent, step, dt);
}

void me_tick_player_move(World& w, Object* pawn, float dt) {
    if (!(dt > 0.f)) return;
    advance_traversal(w, pawn, dt);
    if (!w.is_live(pawn)) return;
    const bool mounting = w.get_byte(pawn, "MovementState") == 27;
    tick_move(w, pawn, dt);
    if (mounting && w.is_live(pawn) && w.get_byte(pawn, "MovementState") == 28) {
        // The mount callback has already selected the tangent and entry
        // velocity. Run PHYS_Flying for this tick. ZipLine's own projection
        // and acceleration start at the next pre-physics call (0x012b2d9b).
        const MeZiplineStep entry{w.get_vec(pawn, "Velocity"), w.get_vec(pawn, "Acceleration"), {}, true};
        fly_zipline(w, pawn, w.get_vec(pawn, "Location"), actor_shape(w, pawn).half_extent, entry, dt);
    }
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
    ladders_.refresh(session);
    const LadderQueries queries(session, ladders_);
    // TdPlayerController.UpdateReactionTime updates GameSpeed each tick.
    // Pad samples and audio use wall time. Apply the previous tick's scale
    // once to the world, including the melee timer and animation graph.
    const float dilation = w.get_float(w.world_info(), "TimeDilation");
    const float game_dt = dilation > 0.f && dilation != 1.f ? sample.dt * dilation : sample.dt;
    const bool gameplay = w.tick(game_dt, [&](bool active, float& dt) {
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
        return true;
    });
    if (gameplay && pawn && w.is_live(pawn)) {
        apply_root_motion(w, pawn);
        // tick_pawn skips flying and the TdGame wall modes. Their swept motion
        // still has to touch ordinary actors (e.g. the zipline checkpoint).
        const auto mode = w.get_byte(pawn, "Physics");
        if (mode == PHYS_Flying || mode == PHYS_WallRunning || mode == PHYS_WallClimbing)
            tick_actor_collision(w, pawn);
        if (w.is_live(pawn)) check_checkpoints(session, pawn);
    }
    audio_tick(sample.dt, !gameplay);
    return gameplay;
}

void register_me_parkour_natives(World& world, Vm& vm) {
    if (vm.world != &world) throw std::logic_error("ME parkour needs the prepared world");
    register_me_swing_natives(vm);
    // Landing spawns a pooled dust emitter. The HUD also writes streak
    // parameters while running. Use the existing engine lifecycle for both.
    if (!world.particle_life()) world.enable_particle_life({});
    register_particle_natives(vm, world);
    register_me_ladder_natives(vm);
    const struct { const char* path; NativeFn fn; } entries[] = {
        {"TdGame.TdMove_Jump.IsOkToJump", is_ok_to_jump},
        {"TdGame.TdMove_Barge.FindAdditionalTargets", barge_targets},
        {"TdGame.TdSkeletalMeshComponent.GetPhysicalMaterialFromBone", bone_material},
        {"TdGame.TdMovementVolume.FindClosestPointOnDSpline", closest_on_spline},
        {"TdGame.TdMovementVolume.GetSlopeOnSpline", spline_slope},
        {"TdGame.TdMove.FindLedgeInFrontOfPlayer", find_ledge_in_front},
        {"TdGame.TdMove.FindLedge", find_ledge_native<false>},
        {"TdGame.TdMove.FindLedgeEx", find_ledge_native<true>},
        {"TdGame.TdMove.TestCanUnCrouch", test_can_uncrouch},
        {"TdGame.TdMove.GetLastMovementTraceInfoStatic", get_last_movement_trace_info_static},
        {"TdGame.TdMove_Slide.FloorDeclineTooSteep", floor_decline_too_steep},
        {"TdGame.TdMove_WallClimb.CheckDoubleJump", check_double_jump},
        {"TdGame.TdMove_WallClimb.DetectPossibleHandPlant", detect_hand_plant},
        {"TdGame.TdMove.MovementTrace", movement_trace},
        {"TdGame.TdMove.MovementTraceForBlockingBetweenActors", trace_between_actors},
        {"TdGame.TdMove.CalculateRelativeExtent", calculate_relative_extent},
        {"TdGame.TdMove.GetMovementExclusionVolume", exclusion_volume},
        {"TdGame.TdMove.GetAimMode", get_aim_mode},
        {"TdGame.TdMove_WallRun.FindWallForward", find_wall<false>},
        {"TdGame.TdMove_WallRun.FindWallSide", find_wall<true>},
        {"TdGame.TdMove_Grab.CheckWallLegPlacement", check_legs},
        {"TdGame.TdMove_Grab.IsHangingFree", hanging_free},
        {"TdGame.TdMove_GrabTransfer.CheckContextMove", grab_transfer},
        {"TdGame.TdAnimNodeBlendList.SetActiveMove", set_active_move},
        {"TdGame.TdHudEffect_ReactionTime.ActivateCharged", activate_charged},
        {"TdGame.TdHudEffectManager.DisplayHit", display_hit},
        {"TdGame.TdMove_Landing.IsLandingOnSoftObject", landing_surface},
        {"TdGame.TdPlayerPawn.CheckValidFloor", check_valid_floor},
        {"TdGame.TdPawn.SetTargetMeshZ", set_target_mesh_z},
        {"TdGame.TdPawn.UpdateLegToWorldMatrix", update_leg_matrix},
        {"TdGame.TdPawn.OffsetMeshXY", offset_mesh_xy},
        {"TdGame.TdPawn.GetAverageSpeed", average_speed},
        {"TdGame.TdPawn.PlayCustomAnim", play_custom_anim},
        {"TdGame.TdAnimNodeSlot.SetBlendOutTime", set_slot_blend_out_time},
        {"TdGame.TdPawn.SetCustomAnimsBlendOutTime", set_custom_anims_blend_out_time},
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
