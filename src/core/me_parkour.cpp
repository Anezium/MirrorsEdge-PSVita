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
    return found;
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

Object* active_move(World& w, Object* pawn) {
    auto* p = w.prop_of(pawn, "Moves");
    if (!p || p->pk != PropKind::Array || prop_element_stride(prop_inner(p)) != sizeof(Object*))
        return nullptr;
    const auto index = w.get_byte(pawn, "MovementState");
    ScriptArray moves;
    std::memcpy(&moves, pawn->props + p->offset, sizeof moves);
    return moves.data && index < moves.num ? static_cast<Object**>(moves.data)[index] : nullptr;
}

int signed_yaw(int yaw) {
    const int wrapped = yaw & 65535;
    return wrapped >= 32768 ? wrapped - 65536 : wrapped;
}

void tick_move(World& w, Object* pawn, float dt) {
    auto* move = active_move(w, pawn);
    if (!move) return;
    // TdMove 0x011f2cf0 dispatches the script timer before advancing age.
    const float timer = w.get_float(move, "Timer");
    if (timer > 0.f) {
        w.set_float(move, "Timer", std::max(0.f, timer - dt));
        if (timer <= dt) w.event(move, "OnTimer");
    }
    w.set_float(move, "MoveActiveTime", w.get_float(move, "MoveActiveTime") + dt);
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

float relative_extent(float base, float x, float y) {
    const float dominant = std::max(std::fabs(x), std::fabs(y));
    return base * (1.f + .8284270167350769f * dominant *
                           detmath::sqrt(std::max(0.f, 1.f - dominant * dominant)));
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
        {"TdGame.TdMove_Landing.IsLandingOnSoftObject", landing_surface},
        {"TdGame.TdPawn.SetTargetMeshZ", set_target_mesh_z},
        {"TdGame.TdPawn.PlayCustomAnim", play_custom_anim},
        {"TdGame.TdPawn.GetCustomAnimation", get_custom_animation},
        {"Engine.Actor.PlaySound", play_sound},
        {"Engine.Actor.Move", move_actor},
    };
    for (const auto& e : entries)
        if (!vm.register_native(e.path, e.fn))
            throw std::runtime_error(std::string("missing ME declaration: ") + e.path);
}
}  // namespace amr
