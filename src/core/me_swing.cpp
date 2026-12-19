#include "me_swing.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <string>

#include "animtree.h"
#include "me_world.h"
#include "movement.h"
#include "particle_source.h"
#include "props.h"
#include "ue_math.h"
#include "world.h"

namespace amr {
namespace {
constexpr float pi = 3.1415926535897932f;

Vec3 offset(Vec3 p, Vec3 d, float amount) {
    return {p.x + amount*d.x, p.y + amount*d.y, p.z + amount*d.z};
}

Vec3 location(World& w, Object* move, float angle) {
    return me_swing_position(w.get_vec(move, "SwingLocation"), w.get_vec(move, "SwingDirection"),
                             w.get_float(move, "SwingPendulumLength"), angle);
}

// AActor::SetLocation checks placement on PC. A bar moves the same flying
// cylinder every frame, so sweep the displacement and let the normal flying
// touch pass update contacts once. FarMoveActor would rescan the entire map.
void move_cylinder(World& w, Object* pawn, const ActorShape& body, Vec3 target) {
    const auto p = body.location;
    const Vec3 delta{target.x - p.x, target.y - p.y, target.z - p.z};
    if (delta.x == 0.f && delta.y == 0.f && delta.z == 0.f) return;
    const auto ext = body.half_extent;
    auto end = target;
    if (auto* cw = collision_world(); cw && w.get_bool(pawn, "bCollideWorld")) {
        const auto filter = blocking_volume_trace_filter(pawn);
        LineTraceQuery query{};
        query.filter = &filter;
        SweepHit hit;
        if (cw->sweep_cylinder(p, end, ext.x, ext.z, &hit, &delta, &query)) end = hit.location;
    }
    CollisionHit hit;
    if (w.get_bool(pawn, "bCollideActors") && actor_blocking_sweep(w, pawn, p, end, ext.x, ext.z, &hit))
        end = hit.location;
    w.set_vec(pawn, "Location", end);
}

void get_pawn_location(Vm& vm, Frame& f, Object* move, uint8_t* result) {
    const float angle = vm.get_float(f);
    vm.finish(f);
    const auto p = location(*vm.world, move, angle);
    if (result) std::memcpy(result, &p, sizeof p);
}

void get_pawn_angle(Vm& vm, Frame& f, Object* move, uint8_t* result) {
    Vec3 p{};
    vm.get_struct(f, &p, sizeof p);
    vm.finish(f);
    auto& w = *vm.world;
    const float angle = me_swing_angle(w.get_vec(move, "SwingLocation"), w.get_vec(move, "SwingDirection"), p);
    if (result) std::memcpy(result, &angle, sizeof angle);
}

// 0x011f3290 tests the proposed grip point against the bar's own brush.
bool can_shimmy(World& w, Object* move, float delta) {
    auto* volume = w.get_object(move, "Volume");
    if (!w.is_live(volume)) return false;
    ActorShape point;
    point.kind = ActorShape::Kind::Box;
    point.location = offset(w.get_vec(move, "SwingLocation"), w.get_vec(move, "BarDirection"), delta);
    return shapes_overlap(point, actor_shape(w, volume));
}

void can_shimmy_native(Vm& vm, Frame& f, Object* move, uint8_t* result) {
    const float delta = vm.get_float(f);
    vm.finish(f);
    const uint32_t ok = can_shimmy(*vm.world, move, delta);
    if (result) std::memcpy(result, &ok, sizeof ok);
}

// 0x011f3170 uses the sequence's current blend weight (+0x98). Playback
// can run backwards, but ShimmyVelocity already carries the direction.
float shimmy_weight(World& w, Object* move, Object* node, AnimTreeRuntime& tree, float remaining) {
    auto* pawn = w.get_object(move, "PawnOwner");
    const bool first = apt::property(pawn, "Mesh1p").object() == tree.component();
    auto* slot = w.get_object(pawn, first ? "CustomFullBodyNode1p" : "CustomFullBodyNode3p");
    const auto index = apt::property(slot, "CustomChildIndex").as<int32_t>(PropKind::Int);
    const auto child = apt::property(slot, "Children").element(index);
    if (index > 0 && child.field("Anim").object() == node)
        return child.field("Weight").as<float>(PropKind::Float);

    // Older slot runtimes do not publish their active child. SwingStrafe
    // requests equal 0.2 s fades in TdMove_Swing.HandleMoveAction.
    const float elapsed = tree.playback_length(node) - remaining;
    return std::clamp(std::min(elapsed, remaining) / .2f, 0.f, 1.f);
}

void update_shimmy(World& w, Object* move, float dt) {
    if (!w.get_bool(move, "bIsShimmying")) return;
    auto* node = w.get_object(move, "CustomAnimNode");
    auto* tree = node ? animtree_runtime_for_object(w, node) : nullptr;
    const float remaining = w.get_float(move, "ShimmyTime");
    const float weight = tree ? shimmy_weight(w, move, node, *tree, remaining) : 0.f;
    const float delta = weight * w.get_float(move, "ShimmyVelocity") * dt;
    if (!tree || !can_shimmy(w, move, delta)) {
        w.event(move, "AbortShimmy");
        return;
    }
    const auto pivot = w.get_vec(move, "SwingLocation");
    w.set_vec(move, "SwingLocation", offset(pivot, w.get_vec(move, "BarDirection"), delta));
    const float left = remaining - dt;
    w.set_float(move, "ShimmyTime", left);
    if (left < 0.f) w.event(move, "AbortShimmy");
}

void update_shimmy_native(Vm& vm, Frame& f, Object* move, uint8_t*) {
    const float dt = vm.get_float(f);
    vm.finish(f);
    update_shimmy(*vm.world, move, dt);
}

void check_for_target_volume(Vm& vm, Frame& f, Object* move, uint8_t* result) {
    Vec3 unused{};
    vm.get_struct(f, &unused, sizeof unused);
    vm.finish(f);
    auto& w = *vm.world;
    auto* volume = w.get_object(move, "Volume");
    Object* target = nullptr;
    // 0x01206770 traces from the volume origin along SwingDirection, even
    // when JumpOff passes a zero vector. Ignore intervening non-swing volumes.
    const float limit = w.get_float(move, "MaxSwingVelocity");
    const float speed = w.get_float(move, "SwingVelocity");
    if (w.is_live(volume) && limit > 0 && speed > 0) {
        const auto d = w.get_vec(move, "SwingDirection");
        const auto start = offset(w.get_vec(volume, "Location"), d, 100.f);
        const auto end = offset(start, d, 500.f / limit * speed);
        auto* pawn = w.get_object(move, "PawnOwner");
        ActorLineTrace query{pawn, ActorTraceTargets::All, true};
        query.flags = 0x408;
        const auto* cls = w.linker().find_class("TdGame.TdSwingVolume");
        for (const auto& hit : actor_trace_hits(w, pawn, start, end, {1,1,1}, false, &query)) {
            if (hit.actor != volume && hit.actor && hit.actor->is_a(cls)) {
                target = hit.actor;
                break;
            }
        }
    }
    if (result) std::memcpy(result, &target, sizeof target);
}
}  // namespace

// PC 0x011f3330 and 0x011f8fb0. Zero hangs vertically below the grip.
Vec3 me_swing_position(Vec3 pivot, Vec3 direction, float length, float angle) {
    auto p = offset(pivot, direction, length * detmath::sin(angle));
    p.z -= length * detmath::cos(angle);
    return p;
}

float me_swing_angle(Vec3 pivot, Vec3 direction, Vec3 location) {
    // Project into the swing plane before normalizing, dropping the bar axis.
    const float dir[]{direction.x, direction.y, direction.z};
    int32_t rot[3];
    vector_to_rot(dir, rot);
    float x[3], y[3], z[3];
    rot_axes(rot[0], rot[1], 0, x, y, z);
    const Vec3 d{location.x - pivot.x, location.y - pivot.y, location.z - pivot.z};
    const float forward = d.x*x[0] + d.y*x[1] + d.z*x[2];
    const float up = d.x*z[0] + d.y*z[1] + d.z*z[2];
    const float size2 = forward*forward + up*up;
    if (size2 < 1.e-8f) return 0.f;
    float angle = detmath::asin(std::clamp(forward / detmath::sqrt(size2), -1.f, 1.f));
    if (up > 0) angle = pi - angle;
    return angle > pi ? angle - 2.f*pi : angle;
}

void MeSwingArc::advance(float dt, float limit, int hint, bool interpolating) {
    // TdMove_Swing 0x0120b800. Pump only in the current direction. The
    // cosine limit applies to the outward half of each swing.
    if (!interpolating) {
        velocity -= detmath::sin(angle) * dt * 10.f;
        velocity -= velocity * dt * .8f;
        if (hint == 3 && velocity >= 0) velocity += dt * 3.f;
        else if (hint == 4 && velocity <= 0) velocity -= dt * 3.f;
    }
    if (angle > 0) velocity = std::min(velocity, limit * detmath::cos(angle));
    if (angle < 0) velocity = std::max(velocity, -limit * detmath::cos(angle));
    if (!interpolating) angle = std::clamp(angle + velocity * dt, -pi, pi);
}

// TdMove's PLM_SimJump (0x011fd501). TdMove_SwingJump sets the speed, target
// and gravity for a transfer. A free release stays in ordinary falling physics.
Vec3 me_swing_transfer_velocity(Vec3 delta, float speed, float vertical, float gravity, float dt) {
    if (!(dt > 0 && speed > 0)) return {};
    const float t = std::max(dt, detmath::sqrt(delta.x*delta.x + delta.y*delta.y) / speed);
    const float g = std::fabs(gravity);
    Vec3 velocity{delta.x / t, delta.y / t, delta.z / t};
    if (t > dt) velocity.z += .5f * g * t;
    else if (delta.z > 0) velocity.z = std::min(velocity.z, 2.f * detmath::sqrt(g * delta.z));
    else velocity.z = std::max(velocity.z, vertical - g * dt);
    return velocity;
}

namespace {
void advance_me_swing(World& w, Object* pawn, const ActorShape& body, Object* move, Object* volume, float dt) {
    const bool turning = w.get_bool(move, "bIsTurning");
    const bool blending = w.get_bool(move, "bIsInterpolatingInto");
    const int hint = turning || w.get_bool(move, "bIsShimmying") ? 0 : w.get_byte(pawn, "MoveActionHint");
    MeSwingArc arc{w.get_float(move, "SwingAngle"), w.get_float(move, "SwingVelocity")};
    const auto sign = [](float x) { return (x > 0.f) - (x < 0.f); };
    const int before = sign(arc.angle);
    arc.advance(dt, w.get_float(move, "MaxSwingVelocity"), hint, blending);
    w.set_float(move, "SwingVelocity", arc.velocity);
    w.set_float(move, "SwingAngle", arc.angle);
    if (turning && sign(arc.angle) != before) w.event(move, "OnTimer");
    update_shimmy(w, move, dt);

    const float angle = w.get_float(move, "SwingAngle");
    auto target = location(w, move, angle);
    if (blending) {
        const auto p = w.get_vec(pawn, "Location");
        const Vec3 delta{target.x - p.x, target.y - p.y, target.z - p.z};
        const float duration = w.get_float(move, "AnimBlendTime");
        if (delta.x*delta.x + delta.y*delta.y + delta.z*delta.z < 4.f || duration <= 0)
            w.set_bool(move, "bIsInterpolatingInto", false);
        else
            target = offset(p, delta, std::min(1.f, w.get_float(move, "MoveActiveTime") / duration));
    }
    if (w.get_bool(volume, "bSnapToCenter")) {
        const auto grip = w.get_vec(move, "SwingLocation"), center = w.get_vec(volume, "Location");
        const Vec3 d{center.x - grip.x, center.y - grip.y, center.z - grip.z};
        if (d.x*d.x + d.y*d.y > 1.e-16f) w.set_vec(move, "SwingLocation", offset(grip, d, 2.f * dt));
    }
    move_cylinder(w, pawn, body, target);
    w.event_parms(move, "SetPawnRotation", [&](Function* fn, uint8_t* args) {
        auto* p = fn->find_prop(names().make("RadAngle"));
        if (!p || p->pk != PropKind::Float) throw VmError{"unexpected TdMove_Swing.SetPawnRotation ABI"};
        std::memcpy(args + p->offset, &angle, sizeof angle);
    });
}

}  // namespace

void MeSwingVolumes::refresh(MeWorld& session) {
    auto& w = session.world;
    const auto revision = w.linker().binding_revision();
    const auto levels = session.volumes.size();
    if (revision == revision_ && levels == levels_) return;
    bars_.clear();
    if (auto* type = w.linker().find_class("TdGame.TdSwingVolume")) {
        size_t slot = 0;
        while (auto* bar = w.next_actor_of_class(type, &slot))
            bars_.push_back({bar, actor_shape(w, bar)});
    }
    const auto same_bar = [&](const Bar& b) { return b.volume == contact_; };
    if (contact_ && std::none_of(bars_.begin(), bars_.end(), same_bar)) {
        // The level that owned the old brush has already gone away.
        if (w.get_object(pawn_, "ActiveMovementVolume") == contact_)
            w.set_object(pawn_, "ActiveMovementVolume", nullptr);
        contact_ = nullptr;
    }
    revision_ = revision;
    levels_ = levels;
}

bool MeSwingVolumes::check(MeWorld& session, Object* pawn, const ActorShape& body, Object* move, float dt) {
    auto& w = session.world;
    if (pawn_ != pawn) {
        pawn_ = pawn;
        contact_ = nullptr;
    }
    refresh(session);
    if (move) {
        auto* volume = w.get_object(move, "Volume");
        const auto attached = [&](const Bar& b) { return b.volume == volume; };
        // Most frames retain the same grip. After a level switch, compare
        // identities before dereferencing a potentially released volume.
        if ((volume != contact_ && std::none_of(bars_.begin(), bars_.end(), attached)) || !w.is_live(volume)) {
            w.set_object(move, "Volume", nullptr);
            w.event(move, "LetGo");
        } else {
            advance_me_swing(w, pawn, body, move, volume, dt);
        }
        return true;
    }

    // TdPawn.Tick calls PawnUpdate while the brush is active. The script
    // tests approach and velocity, then consumes ActiveMovementVolume on
    // a grab. Only a physical exit and re-entry should re-arm the brush.
    Object* contact = nullptr;
    for (const auto& bar : bars_) {
        if (shapes_overlap(body, bar.bounds) && w.is_live(bar.volume) &&
            w.get_bool(bar.volume, "bCollideActors") && w.get_bool(pawn, "bCollideActors")) {
            contact = bar.volume;
            break;
        }
    }
    if (contact != contact_) {
        if (w.is_live(contact_))
            w.call_with_object(contact_, names().make("PawnLeavingVolume"), pawn, "PawnLeavingVolume");
        contact_ = contact;
        if (contact) w.call_with_object(contact, names().make("PawnEnteredVolume"), pawn, "PawnEnteredVolume");
    }
    return contact && w.get_object(pawn, "ActiveMovementVolume") == contact;
}

void register_me_swing_natives(Vm& vm) {
    const struct { const char* path; NativeFn fn; } entries[] = {
        {"TdGame.TdMove_Swing.GetPawnLocation", get_pawn_location},
        {"TdGame.TdMove_Swing.GetPawnAngle", get_pawn_angle},
        {"TdGame.TdMove_Swing.CanShimmy", can_shimmy_native},
        {"TdGame.TdMove_Swing.UpdateShimmy", update_shimmy_native},
        {"TdGame.TdMove_Swing.CheckForTargetVolume", check_for_target_volume},
    };
    for (const auto& e : entries)
        if (!vm.register_native(e.path, e.fn))
            throw std::runtime_error(std::string("missing ME declaration: ") + e.path);
}
}  // namespace amr
