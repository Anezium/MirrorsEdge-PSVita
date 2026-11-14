// Pawn physics and rotation (movement.h).
#include "movement.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "props.h"
#include "world.h"

namespace amr {
namespace {

CollisionWorld* g_collision = nullptr;

float vlen(const Vec3& v) { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }

// Shortest signed delta between two rotator components (65536 per turn).
int32_t rot_delta(int32_t from, int32_t to) {
    int32_t d = (to - from) & 0xFFFF;
    if (d > 32767) d -= 65536;
    return d;
}

int32_t rot_move(int32_t from, int32_t delta, float max_step) {
    if (std::fabs(float(delta)) <= max_step) return from + delta;
    return from + (delta > 0 ? int32_t(max_step) : -int32_t(max_step));
}

}  // namespace

void set_collision_world(CollisionWorld* world) { g_collision = world; }
CollisionWorld* collision_world() { return g_collision; }

void tick_desired_rotation(World& w, Object* pawn, float dt) {
    if (!pawn || !w.get_bool(pawn, "bDesiredRotationSet")) return;
    const Rot3 cur = w.get_rot(pawn, "Rotation");
    const Rot3 want = w.get_rot(pawn, "DesiredRotation");
    const Rot3 rate = w.get_rot(pawn, "RotationRate");
    Rot3 next = cur;
    next.pitch = rot_move(cur.pitch, rot_delta(cur.pitch, want.pitch),
                          std::fabs(float(rate.pitch)) * dt);
    next.yaw = rot_move(cur.yaw, rot_delta(cur.yaw, want.yaw), std::fabs(float(rate.yaw)) * dt);
    next.roll = rot_move(cur.roll, rot_delta(cur.roll, want.roll),
                         std::fabs(float(rate.roll)) * dt);
    if (next.pitch != cur.pitch || next.yaw != cur.yaw || next.roll != cur.roll)
        w.set_rot(pawn, "Rotation", next);
    if (next.pitch == want.pitch && next.yaw == want.yaw && next.roll == want.roll) {
        w.set_bool(pawn, "bDesiredRotationSet", false);
        if (w.get_bool(pawn, "bUnlockWhenReached")) w.set_bool(pawn, "bLockDesiredRotation", false);
    }
}

float tick_pawn(World& w, Object* pawn, float dt) {
    if (!pawn || !pawn->props || dt <= 0.f) return 0.f;
    const uint8_t physics = w.get_byte(pawn, "Physics");
    if (physics != PHYS_Walking && physics != PHYS_Falling) return 0.f;
    if (physics == PHYS_Falling)
        w.note_once("Pawn physics: no collision geometry; PHYS_Falling is held on the pawn's "
                    "current Z plane (no gravity)");
    else
        w.note_once("Pawn physics: no collision geometry; walking on the pawn's current Z plane");

    Vec3 loc = w.get_vec(pawn, "Location");
    Vec3 vel = w.get_vec(pawn, "Velocity");
    Vec3 acc = w.get_vec(pawn, "Acceleration");
    const float ground_speed = std::fabs(w.get_float(pawn, "GroundSpeed"));

    // The walking plane: the pawn never leaves the Z it has now (no collision
    // geometry, no floor, no gravity). PHYS_Falling is kept on the plane too,
    // which is the divergence logged in docs/KNOWN_DIVERGENCES.md.
    vel.z = 0.f;
    acc.z = 0.f;

    const float acc_size = vlen(acc);
    if (acc_size > 0.0001f) {
        // Acceleration is a force in uu/s^2, as APawn::physWalking integrates
        // it. The script already capped its size at Pawn.AccelRate.
        const float rate = std::max(0.f, std::fabs(w.get_float(pawn, "AccelRate")));
        const float a = rate > 0.f ? std::min(acc_size, rate) : acc_size;
        vel.x += acc.x / acc_size * a * dt;
        vel.y += acc.y / acc_size * a * dt;
        const float speed = vlen(vel);
        if (ground_speed > 0.f && speed > ground_speed) {
            const float k = ground_speed / speed;
            vel.x *= k;
            vel.y *= k;
        }
    } else {
        // GroundFriction from the default physics volume (8 s^-1): the speed
        // loses `friction * dt` of itself each frame, so it decays
        // geometrically while nothing accelerates the pawn.
        const float speed = vlen(vel);
        if (speed > 0.0001f) {
            const float left = std::max(0.f, speed * (1.f - kDefaultGroundFriction * dt));
            const float k = left / speed;
            vel.x *= k;
            vel.y *= k;
        }
    }

    const Vec3 start = loc;
    loc.x += vel.x * dt;
    loc.y += vel.y * dt;
    if (CollisionWorld* cw = collision_world()) {
        // One call: the future collision world. With no geometry installed the
        // sweep never blocks and the move is the full Delta.
        Vec3 hit{};
        Vec3 normal{};
        Object* hit_actor = nullptr;
        const float radius = 34.f;   // Engine.Pawn's cylinder defaults are not in the cooked script
        const float half_height = 88.f;
        if (cw->sweep_cylinder(start, loc, radius, half_height, &hit, &normal, &hit_actor)) {
            loc = hit;
            const float along = vel.x * normal.x + vel.y * normal.y;
            if (along < 0.f) {
                vel.x -= normal.x * along;
                vel.y -= normal.y * along;
            }
        }
    }
    w.set_vec(pawn, "Velocity", vel);
    w.set_vec(pawn, "Location", loc);
    tick_desired_rotation(w, pawn, dt);
    return vlen(Vec3{loc.x - start.x, loc.y - start.y, loc.z - start.z});
}

}  // namespace amr
