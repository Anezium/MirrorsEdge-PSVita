// Pawn physics and rotation (movement.h): the APawn walking/falling pass over
// the level collision world.
#include "movement.h"
#include "level_collision.h"

#include "perf.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>

#include "linker.h"
#include "names.h"
#include "props.h"
#include "world.h"
#include "actor_collision.h"
#include "detmath.h"

namespace amr {
namespace {

CollisionWorld* g_collision = nullptr;
std::unique_ptr<GeometryCollisionWorld> g_level_world;   // traces: every loaded level
std::vector<std::string> g_level_names;
std::unique_ptr<LevelCollisionWorld> g_level_forest;
std::map<const Object*, PawnMovementInfo> g_pawn_info;

constexpr float kContactNudge = 0.05f;

// AMR_MOVE_TRACE=1 prints every sweep contact the walking/falling pass makes,
// with the triangle, the normal and the remaining delta, for replay analysis.
bool move_trace() {
    static const bool on = std::getenv("AMR_MOVE_TRACE") != nullptr;
    return on;
}

long g_move_tick = -1;  // the last tick_pawn call, for the contact trace

void trace_contact(const char* what, int iteration, const SweepHit& hit, const Vec3& delta,
                   const Vec3& vel) {
    if (!move_trace()) return;
    std::printf(
        "move tick %ld %s i%d t%.4f loc (%.3f, %.3f, %.3f) n (%.4f, %.4f, %.4f) d (%.3f, %.3f, %.3f) "
        "v (%.2f, %.2f, %.2f) %s tri %d actor %s comp %s\n",
        g_move_tick, what, iteration, double(hit.time), double(hit.location.x), double(hit.location.y),
        double(hit.location.z), double(hit.normal.x), double(hit.normal.y),
        double(hit.normal.z), double(delta.x), double(delta.y), double(delta.z),
        double(vel.x), double(vel.y), double(vel.z),
        collision_source_name(hit.source), int(hit.triangle),
        hit.actor ? hit.actor->path().c_str() : "-",
        hit.component ? hit.component->path().c_str() : "-");
    auto* world = dynamic_cast<GeometryCollisionWorld*>(movement_collision());
    Vec3 v[3];
    auto* forest=dynamic_cast<LevelCollisionWorld*>(movement_collision());
    if (hit.triangle >= 0 && ((world && world->geometry.triangle_vertices(size_t(hit.triangle),v)) ||
        (forest && forest->triangle_vertices(size_t(hit.triangle),v)))) {
        std::printf("  tri %d corners (%.3f, %.3f, %.3f) (%.3f, %.3f, %.3f) (%.3f, %.3f, %.3f)\n",
                    int(hit.triangle), double(v[0].x), double(v[0].y), double(v[0].z),
                    double(v[1].x), double(v[1].y), double(v[1].z), double(v[2].x),
                    double(v[2].y), double(v[2].z));
    }
}

float vlen(const Vec3& v) { return detmath::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }
float vlen_xy(const Vec3& v) { return detmath::sqrt(v.x * v.x + v.y * v.y); }
float vdot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3 vsub(const Vec3& a, const Vec3& b) { return Vec3{a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 vadd(const Vec3& a, const Vec3& b) { return Vec3{a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 vmul(const Vec3& a, float s) { return Vec3{a.x * s, a.y * s, a.z * s}; }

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

// --- pawn properties -------------------------------------------------------
Property* prop_on(Object* o, const char* name) {
    return o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
}

float pawn_float(World& w, Object* pawn, const char* name, float def) {
    Property* p = w.prop_of(pawn, name);
    float v = def;
    if (p && p->pk == PropKind::Float && p->size() >= 4 && pawn->props)
        std::memcpy(&v, pawn->props + p->offset, 4);
    return v;
}

float object_float(Object* o, const char* name, float def) {
    Property* p = prop_on(o, name);
    float v = def;
    if (p && p->pk == PropKind::Float && p->size() >= 4 && o && o->props)
        std::memcpy(&v, o->props + p->offset, 4);
    return v;
}

// CollisionComponent is a ComponentProperty, which World::get_object does not
// read; the cylinder carries CollisionRadius and CollisionHeight (half height).
Object* pawn_component(World& w, Object* pawn) {
    Property* p = w.prop_of(pawn, "CollisionComponent");
    Object* v = nullptr;
    if (p && (p->pk == PropKind::Object || p->pk == PropKind::Component) && pawn->props)
        std::memcpy(&v, pawn->props + p->offset, sizeof v);
    return v;
}

struct PawnShape {
    float radius = kDefaultCollisionRadius;
    float half_height = kDefaultCollisionHalfHeight;
};

// The cylinder is approximated by the axis-aligned box inscribed in it, so a
// box corner never reaches outside the real cylinder: half-size
// (radius/sqrt(2), radius/sqrt(2), CollisionHeight).
Vec3 pawn_extent(const PawnShape& s) {
    const float r = s.radius * 0.70710678f;
    return Vec3{r, r, s.half_height};
}

PawnShape pawn_shape(World& w, Object* pawn) {
    PawnShape s;
    Object* comp = pawn_component(w, pawn);
    if (!comp) return s;
    const float r = object_float(comp, "CollisionRadius", s.radius);
    const float h = object_float(comp, "CollisionHeight", s.half_height);
    if (r > 0.5f) s.radius = r;
    if (h > 0.5f) s.half_height = h;
    return s;
}

float gravity_z(World& w, Object* pawn) {
    if (Object* pv = w.get_object(pawn, "PhysicsVolume")) {
        Property* gp = prop_on(pv, "Gravity");
        if (gp && gp->pk == PropKind::Struct && gp->size() >= 12 && pv->props) {
            Vec3 g{};
            std::memcpy(&g, pv->props + gp->offset, sizeof g);
            if (g.z != 0.f) return g.z;
        }
    }
    Object* wi = w.world_info();
    if (wi) {
        float g = w.get_float(wi, "GlobalGravityZ");
        if (g == 0.f) g = w.get_float(wi, "DefaultGravityZ");
        if (g != 0.f) return g;
    }
    return kDefaultGravityZ;
}

float terminal_velocity(World& w, Object* pawn) {
    if (Object* pv = w.get_object(pawn, "PhysicsVolume")) {
        const float t = object_float(pv, "TerminalVelocity", kDefaultTerminalVelocity);
        if (t > 0.f) return t;
    }
    return kDefaultTerminalVelocity;
}

float max_step_height(World& w, Object* pawn) {
    const float v = pawn_float(w, pawn, "MaxStepHeight", kDefaultMaxStepHeight);
    return v > 0.f ? v : kDefaultMaxStepHeight;
}

float walkable_floor_z(World& w, Object* pawn) {
    const float v = pawn_float(w, pawn, "WalkableFloorZ", kDefaultWalkableFloorZ);
    return v > 0.f && v <= 1.f ? v : kDefaultWalkableFloorZ;
}

// --- events ----------------------------------------------------------------
void fill_object_parm(Function* fn, uint8_t* parms, const char* name, Object* value) {
    Property* p = fn->find_prop(names().make(name));
    if (p && (p->pk == PropKind::Object || p->pk == PropKind::Component))
        std::memcpy(parms + p->offset, &value, sizeof value);
}

void fill_vec_parm(Function* fn, uint8_t* parms, const char* name, const Vec3& value) {
    Property* p = fn->find_prop(names().make(name));
    if (p && p->pk == PropKind::Struct && p->size() >= 12)
        std::memcpy(parms + p->offset, &value, 12);
}

// Height of the pawn above a floor hit's centre, i.e. the contact of the box.
Vec3 box_contact(const SweepHit& hit, float half_height) {
    return Vec3{hit.location.x, hit.location.y, hit.location.z - half_height};
}

void report_wall(World& w, Object* pawn, const SweepHit& hit) {
    w.event_parms(
        pawn, "HitWall",
        [&](Function* fn, uint8_t* p) {
            fill_vec_parm(fn, p, "HitNormal", hit.normal);
            fill_object_parm(fn, p, "Wall", hit.actor);
            fill_object_parm(fn, p, "WallComp", hit.component);
        });
}

void report_bump(World& w, Object* pawn, Object* other, Object* other_component,
                 const Vec3& normal) {
    // The engine sends Bump instead of HitWall when the blocker is an actor
    // with a collision primitive (another pawn, a movable prop). The level's
    // BSP, brushes and placed meshes go through HitWall.
    if (!other) return;
    w.event_parms(pawn, "Bump", [&](Function* fn, uint8_t* p) {
        fill_object_parm(fn, p, "Other", other);
        fill_object_parm(fn, p, "OtherComp", other_component);
        fill_vec_parm(fn, p, "HitNormal", normal);
    });
    w.event_parms(other, "Bump", [&](Function* fn, uint8_t* p) {
        fill_object_parm(fn, p, "Other", pawn);
        fill_object_parm(fn, p, "OtherComp", nullptr);
        fill_vec_parm(fn, p, "HitNormal", normal);
    });
}

void report_landed(World& w, Object* pawn, const SweepHit& floor) {
    w.event_parms(pawn, "Landed", [&](Function* fn, uint8_t* p) {
        fill_vec_parm(fn, p, "HitNormal", floor.normal);
        fill_object_parm(fn, p, "FloorActor", floor.actor);
    });
}

// --- queries ---------------------------------------------------------------
bool trace(CollisionWorld& cw, const Vec3& start, const Vec3& end, const PawnShape& s,
           SweepHit* hit) {
    return cw.sweep_cylinder(start, end, s.radius, s.half_height, hit);
}

// Finds the walkable floor under the pawn (APawn::FindFloor): a downward box
// sweep of CollisionHeight + MaxStepHeight, rejected when the surface is
// steeper than WalkableFloorZ or higher than a step.
bool find_floor(World& w, CollisionWorld& cw, Object* pawn, const PawnShape& s,
                const Vec3& loc, SweepHit* out) {
    perf::Zone zone(perf::kMoveFloor);
    const float max_step = max_step_height(w, pawn);
    const float walkable = walkable_floor_z(w, pawn);
    const Vec3 end{loc.x, loc.y, loc.z - (s.half_height + max_step + 0.1f)};
    SweepHit hit;
    // Only walkable-normal triangles can be the floor: a t=0 touch of a wall
    // must not steal the hit from the surface the pawn stands on.
    if (!cw.line_trace(loc, end, pawn_extent(s), &hit, nullptr, walkable, true)) return false;
    if (hit.normal.z < walkable) return false;
    // A walkable surface up to MaxStepHeight below the centre is the floor
    // (a ramp or a step the horizontal move reached).
    if (hit.location.z > loc.z + max_step + 0.05f) return false;
    if (out) *out = hit;
    return true;
}

// One move with UE3's sliding: sweep, advance to the contact, remove the
// into-surface part of the remaining delta and of the velocity, nudge off the
// surface and repeat. `wall` records the steepest blocking surface.
struct SlideResult {
    bool full = true;
    int walls = 0;
    SweepHit wall;
    bool floor = false;
    SweepHit floor_hit;
    float leftover = 0.f;  // |remaining delta| when the slide gave up
};

SlideResult slide_move(World& w, CollisionWorld& cw, Object* pawn, const PawnShape& s,
                       Vec3* loc, Vec3* vel, Vec3 delta) {
    perf::Zone zone(perf::kMoveSlide);
    SlideResult out;
    const float walkable_z = walkable_floor_z(w, pawn);
    for (int iteration = 0; iteration < 3; ++iteration) {
        if (vlen(delta) < 1e-4f) return out;
        SweepHit hit;
        bool blocked = trace(cw, *loc, vadd(*loc, delta), s, &hit);
        // A blocking actor (pawn, movable prop) is part of the move as well;
        // the level collision world holds the placed geometry.
        SweepHit actor_hit;
        bool actor_blocked;
        {
            perf::Zone az(perf::kMoveActors);
            actor_blocked = actor_blocking_sweep(w, pawn, *loc, vadd(*loc, delta), s.radius,
                                                 s.half_height, &actor_hit);
        }
        if (actor_blocked &&
            (!blocked || actor_hit.time <= hit.time)) {
            hit = actor_hit;
            blocked = true;
        }
        if (!blocked) {
            *loc = vadd(*loc, delta);
            return out;
        }
        out.full = false;
        trace_contact("hit", iteration, hit, delta, *vel);
        const bool touching = hit.time <= 1e-4f;
        if (!touching) *loc = hit.location;
        Vec3 rem = vmul(delta, 1.f - std::max(0.f, std::min(1.f, hit.time)));
        if (hit.normal.z >= walkable_z) {
            // A floor or a walkable ramp: stop falling into it and keep the
            // move along its plane. A t=0 touch (the box rides on the surface)
            // advances the rest horizontally; the floor pass follows the
            // surface, so no step is invented here.
            out.floor = true;
            out.floor_hit = hit;
            if (vel->z < 0.f) vel->z = 0.f;
            if (touching) {
                const float dn = vdot(rem, hit.normal);
                if (dn < 0.f) rem = vsub(rem, vmul(hit.normal, dn));
                *loc = vadd(*loc, rem);
                return out;
            }
        } else {
            const float vn = vdot(*vel, hit.normal);
            if (vn > 1.0f) {
                // The swept box caught a corner with a clipped normal it is
                // already moving away from: stop instead of letting a nudge
                // push the pawn backwards along the corner.
                ++out.walls;
                out.wall = hit;
                trace_contact("corner-stop", iteration, hit, delta, *vel);
                return out;
            }
            ++out.walls;
            out.wall = hit;
            if (vn < 0.f) *vel = vsub(*vel, vmul(hit.normal, vn));
            // A second touching hit in the same move is a corner: the box
            // cannot slide past it without being pushed through geometry.
            if (touching && iteration > 0) {
                trace_contact("corner-touch", iteration, hit, delta, *vel);
                return out;
            }
        }
        if (hit.normal.z >= walkable_z) {
            const float dn = vdot(rem, hit.normal);
            if (dn < 0.f) rem = vsub(rem, vmul(hit.normal, dn));
        } else {
            // A wall: the walking pass slides in the floor plane, so the
            // remainder is projected onto the wall's *vertical* direction.
            // A 3D projection followed by dropping the rise would leave a
            // residual component into the wall (the two are not the same
            // vector), and the next sweep would read it as still entering.
            const float nx = hit.normal.x, ny = hit.normal.y;
            const float n2 = nx * nx + ny * ny;
            const float dn2 = rem.x * nx + rem.y * ny;
            if (n2 > 1e-8f && dn2 < 0.f) {
                rem.x -= nx * dn2 / n2;
                rem.y -= ny * dn2 / n2;
            }
            rem.z = 0.f;
        }
        if (vlen(rem) < 1e-3f) {
            out.leftover = vlen(rem);
            return out;
        }
        delta = rem;
        out.leftover = vlen(rem);
    }
    out.full = false;
    return out;
}

// APawn::MoveSmooth's step-up: raise by MaxStepHeight, move the full delta
// horizontally, then drop onto a walkable floor no more than MaxStepHeight
// below the raised start. Used only when the flat move is blocked by a wall.
bool try_step_up(World& w, CollisionWorld& cw, Object* pawn, const PawnShape& s,
                 const Vec3& loc, const Vec3& delta, Vec3* out) {
    const float max_step = max_step_height(w, pawn);
    const float walkable = walkable_floor_z(w, pawn);
    const Vec3 up{loc.x, loc.y, loc.z + max_step};
    SweepHit raised;
    if (cw.line_trace(up, vadd(up, delta), pawn_extent(s), &raised, nullptr, -2.f, true))
        return false;
    const Vec3 top = vadd(up, delta);
    SweepHit floor;
    if (!cw.line_trace(top, Vec3{top.x, top.y, top.z - (max_step + 1.f)}, pawn_extent(s), &floor,
                       nullptr, walkable, true))
        return false;
    // A step's top is flat; a sloped hull is a wall, not a stair. The landing
    // x/y are the target x/y, so a sloped contact cannot drag the pawn back.
    if (floor.normal.z < std::max(walkable, 0.9f)) return false;
    const float drop = top.z - floor.location.z;
    if (drop <= 0.01f || drop > max_step + 0.5f) return false;
    *out = Vec3{top.x, top.y, floor.location.z};
    return true;
}

// --- property writes -------------------------------------------------------
void set_floor(World& w, Object* pawn, const PawnShape& s, const SweepHit& floor) {
    w.set_vec(pawn, "Floor", box_contact(floor, s.half_height));
    if (floor.actor) w.set_object(pawn, "Base", floor.actor);
}

// --- the two physics states ------------------------------------------------
// AlicePawn Walking tail (retail 0x82AD27F8-0x82AD286C, SPEC-W1-alice-lockon-
// locomotion): dispatch the controller's UpdateLockonDeltaRot through its
// current state, then add a nonzero LockonModeDeltaYaw to the pawn yaw with the
// existing pitch and roll. No per-second cap or DeltaTime factor applies.
void lockon_walking_tail(World& w, Object* pawn) {
    static Class* alice_pawn = nullptr;
    static Class* alice_controller = nullptr;
    static const Linker* linker = nullptr;
    if (linker != &w.linker()) {
        linker = &w.linker();
        alice_pawn = w.linker().find_class("AliceGame.AlicePawn");
        alice_controller = w.linker().find_class("AliceGame.AlicePlayerController");
    }
    if (!alice_pawn || !alice_controller || !pawn->is_a(alice_pawn)) return;
    Object* controller = w.get_object(pawn, "Controller");
    if (!controller || !controller->is_a(alice_controller) || !w.is_live(controller)) return;
    w.event(controller, "UpdateLockonDeltaRot");
    const Property* p = prop_on(controller, "LockonModeDeltaYaw");
    if (!p || p->pk != PropKind::Int || !controller->props) return;
    int32_t delta = 0;
    std::memcpy(&delta, controller->props + p->offset, sizeof delta);
    if (!delta) return;
    Rot3 rotation = w.get_rot(pawn, "Rotation");
    rotation.yaw += delta;
    w.set_rot(pawn, "Rotation", rotation);
}

namespace {
// The root-motion inputs of APawn::CalcVelocity: RMM_Velocity (1) or RMM_Accel
// (3) once the mesh's previous mode is not RMM_Ignore (2), unless the pawn
// forces regular velocity. Taking it clears the accumulated RootMotionDelta.
struct RootMotionDrive {
    bool accel_mode = false, velocity_mode = false;
    Vec3 translation{0, 0, 0};
    float magnitude = 0.f;
};

RootMotionDrive take_root_motion(World& w, Object* pawn, float dt) {
    RootMotionDrive drive;
    Object* mesh = nullptr;
    if (const Property* p = w.prop_of(pawn, "Mesh"); p && pawn->props &&
        (p->pk == PropKind::Component || p->pk == PropKind::Object))
        std::memcpy(&mesh, pawn->props + p->offset, sizeof mesh);
    if (!mesh || !mesh->props || dt <= 0.f || w.get_bool(pawn, "bForceRegularVelocity")) return drive;
    const uint8_t mode = w.get_byte(mesh, "RootMotionMode");
    if ((mode != 1 && mode != 3) || w.get_byte(mesh, "PreviousRMM") == 2) return drive;
    const Property* atom = w.prop_of(mesh, "RootMotionDelta");
    const Struct* type = atom ? prop_struct_type(const_cast<Property*>(atom)) : nullptr;
    const Property* translation = type ? type->find_prop(names().make("Translation")) : nullptr;
    if (!translation) return drive;
    std::memcpy(&drive.translation, mesh->props + atom->offset + translation->offset, sizeof drive.translation);
    const Vec3 zero{0, 0, 0};
    std::memcpy(mesh->props + atom->offset + translation->offset, &zero, sizeof zero);
    drive.accel_mode = mode == 3;
    drive.velocity_mode = mode == 1;
    drive.magnitude = vlen(drive.translation) / dt;
    return drive;
}
}  // namespace

// APawn::CalcVelocity's slide lane in RMM_Accel: with bSlidingToTarget set
// and elapsed below the duration, advance the elapsed clock by dt; at the
// crossing or the exact end clear the flag and both time fields. The lane
// stays active for this calculation and returns SlideToTargetDeltaVel.
Vec3 take_slide_velocity(World& w, Object* pawn, float dt) {
    if (!w.get_bool(pawn, "bSlidingToTarget")) return Vec3{0, 0, 0};
    const float duration = w.get_float(pawn, "SlideToTargetDuration");
    float elapsed = w.get_float(pawn, "SlideToTargetTimeAccumulated");
    if (!(elapsed < duration)) return Vec3{0, 0, 0};
    elapsed += dt;
    if (elapsed >= duration) {
        w.set_bool(pawn, "bSlidingToTarget", false);
        w.set_float(pawn, "SlideToTargetDuration", 0.f);
        w.set_float(pawn, "SlideToTargetTimeAccumulated", 0.f);
    } else {
        w.set_float(pawn, "SlideToTargetTimeAccumulated", elapsed);
    }
    return w.get_vec(pawn, "SlideToTargetDeltaVel");
}

float phys_walking(World& w, Object* pawn, float dt, const PawnShape& s, PawnMovementInfo* info) {
    Vec3 loc = w.get_vec(pawn, "Location");
    Vec3 vel = w.get_vec(pawn, "Velocity");
    Vec3 acc = w.get_vec(pawn, "Acceleration");
    float ground_speed = std::fabs(w.get_float(pawn, "GroundSpeed"));
    if (info->use_desired_speed)
        ground_speed *= std::max(0.f, w.get_float(pawn, "DesiredSpeed"));
    const RootMotionDrive root = take_root_motion(w, pawn, dt);
    if (root.velocity_mode) ground_speed = root.magnitude;
    // A walking pawn has no vertical velocity; the floor holds it up.
    vel.z = 0.f;
    acc.z = 0.f;

    const float acc_size = vlen(acc);
    if (root.accel_mode) {
        // CalcVelocity in RMM_Accel: the animation's world delta over dt is
        // the velocity, plus an active slide's velocity; the acceleration
        // follows it.
        const Vec3 slide = take_slide_velocity(w, pawn, dt);
        vel = Vec3{root.translation.x / dt + slide.x, root.translation.y / dt + slide.y, 0.f};
        w.set_vec(pawn, "Acceleration", Vec3{vel.x / dt, vel.y / dt, 0.f});
    } else if (acc_size > 0.0001f) {
        // Acceleration is a force in uu/s^2, as APawn::physWalking integrates
        // it. The script already capped its size at Pawn.AccelRate.
        const float rate = std::max(0.f, std::fabs(w.get_float(pawn, "AccelRate")));
        const float a = rate > 0.f ? std::min(acc_size, rate) : acc_size;
        vel.x += acc.x / acc_size * a * dt;
        vel.y += acc.y / acc_size * a * dt;
        const float speed = vlen_xy(vel);
        if ((info->use_desired_speed || ground_speed > 0.f) && speed > ground_speed) {
            const float k = ground_speed / speed;
            vel.x *= k;
            vel.y *= k;
        }
    } else {
        // GroundFriction from the default physics volume (8 s^-1): the speed
        // loses `friction * dt` of itself each frame, so it decays
        // geometrically while nothing accelerates the pawn.
        const float friction = w.get_object(pawn, "PhysicsVolume")
                                   ? object_float(w.get_object(pawn, "PhysicsVolume"),
                                                  "GroundFriction", kDefaultGroundFriction)
                                   : kDefaultGroundFriction;
        const float speed = vlen_xy(vel);
        if (info->native_braking) {
            vel = brake_walking_velocity(vel, dt, friction);
            // CalcVelocity also applies the cooked current speed cap while
            // braking (UpdateAccel changes it to 150 on a half-turn).
            const float braking_speed = vlen_xy(vel);
            if (ground_speed > 0.f && braking_speed > ground_speed)
                vel = vmul(vel, ground_speed / braking_speed);
        } else if (speed > 0.0001f) {
            const float left = std::max(0.f, speed * (1.f - friction * dt));
            const float k = left / speed;
            vel.x *= k;
            vel.y *= k;
        }
    }

    const Vec3 start = loc;
    Vec3 delta{vel.x * dt, vel.y * dt, 0.f};
    CollisionWorld* cw = movement_collision_for(start);
    SlideResult slide;
    if (cw && vlen(delta) > 1e-4f) {
        // Try the step first when the flat move is blocked by a steep surface:
        // APawn::MoveSmooth's raised retry.
        SweepHit first;
        if (trace(*cw, start, vadd(start, delta), s, &first) && first.normal.z < walkable_floor_z(w, pawn)) {
            Vec3 stepped;
            if (try_step_up(w, *cw, pawn, s, start, delta, &stepped)) {
                loc = stepped;
                slide.full = true;
            } else {
                slide = slide_move(w, *cw, pawn, s, &loc, &vel, delta);
            }
        } else {
            slide = slide_move(w, *cw, pawn, s, &loc, &vel, delta);
        }
    } else {
        loc = vadd(loc, delta);
    }

    const float moved = vlen(vsub(loc, start));
    if (move_trace() && vlen(delta) > 1.f && moved < 0.1f * vlen(delta))
        std::printf("nomove tick %ld want %.3f got %.3f walls %d leftover %.3f\n",
                    g_move_tick, double(vlen(delta)), double(moved), slide.walls,
                    double(slide.leftover));
    if (slide.walls > 0) {
        info->wall_hits = slide.walls;
        info->wall_hit_total += slide.walls;
        info->last_wall_normal = slide.wall.normal;
        info->last_wall_actor = slide.wall.actor;
        info->last_wall_component = slide.wall.component;
        info->last_wall_source = slide.wall.source;
        info->last_wall_triangle = slide.wall.triangle;
        info->last_wall_time = slide.wall.time;
        // A blocking actor (another pawn, a movable cylinder) is bumped; the
        // level's BSP, brushes and placed meshes are walls.
        if (slide.wall.actor && slide.wall.source == CollisionSource::Synthetic) {
            report_bump(w, pawn, slide.wall.actor, slide.wall.component, slide.wall.normal);
        } else {
            report_wall(w, pawn, slide.wall);
        }
        // The script may leave the walking state from HitWall or Bump.
        if (w.get_byte(pawn, "Physics") != PHYS_Walking) {
            w.set_vec(pawn, "Velocity", vel);
            w.set_vec(pawn, "Location", loc);
            return moved;
        }
    }

    SweepHit floor;
    if (cw && find_floor(w, *cw, pawn, s, loc, &floor)) {
        loc.z = floor.location.z;
        info->on_floor = true;
        info->floor_normal = floor.normal;
        set_floor(w, pawn, s, floor);
    } else if (cw) {
        // No walkable floor within a step: APawn::physWalking switches to
        // falling, and the next tick integrates gravity.
        info->on_floor = false;
        w.set_byte(pawn, "Physics", PHYS_Falling);
    }

    // The floor holds a walking pawn up: the slide's projection may have
    // left an upward component, but PHYS_Walking does not move in Z.
    vel.z = 0.f;
    // Velocity follows the distance actually moved (APawn::physWalking): a
    // blocked or sliding move must not keep reporting the desired speed.
    const float wanted = vlen_xy(delta);
    const float got = vlen_xy(Vec3{loc.x - start.x, loc.y - start.y, 0.f});
    if (wanted > 1e-3f && got < wanted - 1e-3f) {
        const float k = got / wanted;
        vel.x *= k;
        vel.y *= k;
    }
    w.set_vec(pawn, "Velocity", vel);
    w.set_vec(pawn, "Location", loc);
    // The Walking tail runs only when Walking reaches it; the early returns
    // above and a fall out of Walking bypass it.
    if (w.get_byte(pawn, "Physics") == PHYS_Walking) lockon_walking_tail(w, pawn);
    return vlen(vsub(loc, start));
}

float phys_falling(World& w, Object* pawn, float dt, const PawnShape& s, PawnMovementInfo* info) {
    Vec3 loc = w.get_vec(pawn, "Location");
    Vec3 vel = w.get_vec(pawn, "Velocity");
    Vec3 acc = w.get_vec(pawn, "Acceleration");
    const float gz = gravity_z(w, pawn);
    const float terminal = terminal_velocity(w, pawn);
    const float air_control = kDefaultAirControl;

    // APawn::physFalling: the controller's acceleration only steers a little in
    // the air, then gravity integrates and the fall speed is clamped.
    vel.x += acc.x * air_control * dt;
    vel.y += acc.y * air_control * dt;
    vel.z += gz * dt;
    if (vel.z < -terminal) vel.z = -terminal;

    const Vec3 start = loc;
    Vec3 delta{vel.x * dt, vel.y * dt, vel.z * dt};
    CollisionWorld* cw = movement_collision_for(start);
    SlideResult slide;
    if (cw && vlen(delta) > 1e-4f) {
        slide = slide_move(w, *cw, pawn, s, &loc, &vel, delta);
    } else {
        loc = vadd(loc, delta);
    }
    info->falling_ticks++;
    if (slide.walls > 0) {
        info->wall_hits = slide.walls;
        info->wall_hit_total += slide.walls;
        info->last_wall_normal = slide.wall.normal;
        info->last_wall_actor = slide.wall.actor;
        info->last_wall_component = slide.wall.component;
        info->last_wall_source = slide.wall.source;
        info->last_wall_triangle = slide.wall.triangle;
        info->last_wall_time = slide.wall.time;
        if (slide.wall.actor && slide.wall.source == CollisionSource::Synthetic)
            report_bump(w, pawn, slide.wall.actor, slide.wall.component, slide.wall.normal);
        else
            report_wall(w, pawn, slide.wall);
    }

    SweepHit floor;
    const bool landed = cw && find_floor(w, *cw, pawn, s, loc, &floor) && vel.z <= 0.01f;
    if (landed) {
        loc.z = floor.location.z;
        vel.z = 0.f;
        w.set_byte(pawn, "Physics", PHYS_Walking);
        info->on_floor = true;
        info->floor_normal = floor.normal;
        info->landings++;
        set_floor(w, pawn, s, floor);
        w.set_vec(pawn, "Velocity", vel);
        w.set_vec(pawn, "Location", loc);
        report_landed(w, pawn, floor);
        return vlen(vsub(loc, start));
    }
    info->on_floor = false;
    // Falling integrates gravity but a blocked move must not keep reporting
    // the speed it could not apply.
    const float wanted = vlen(delta);
    const float got = vlen(vsub(loc, start));
    if (wanted > 1e-3f && got < wanted - 1e-3f) {
        const float k = got / wanted;
        vel.x *= k;
        vel.y *= k;
        vel.z *= k;
    }
    w.set_vec(pawn, "Velocity", vel);
    w.set_vec(pawn, "Location", loc);
    return vlen(vsub(loc, start));
}

}  // namespace

void alice_lockon_walking_tail(World& w, Object* pawn) { lockon_walking_tail(w, pawn); }

void set_collision_world(CollisionWorld* world) { g_collision = world; }

CollisionWorld* collision_world() { return g_collision; }
CollisionWorld* movement_collision() { return g_collision; }

CollisionWorld* movement_collision_for(const Vec3&) { return movement_collision(); }

bool GeometryCollisionWorld::sweep_cylinder(const Vec3& start, const Vec3& end, float radius,
                                            float half_height, SweepHit* hit) {
    const float r = radius * 0.70710678f;
    CollisionHit h = geometry.line_trace(start, end, Vec3{r, r, half_height}, nullptr, -2.f, true);
    if (!h.hit) return false;
    if (hit) *hit = h;
    return true;
}

bool GeometryCollisionWorld::line_trace(const Vec3& start, const Vec3& end, const Vec3& extent,
                                        SweepHit* hit, const Object* only_component,
                                        float min_normal_z, bool cull_backfaces,
                                        const CollisionActorFilter* actor_filter) {
    CollisionHit h =
        geometry.line_trace(start, end, extent, only_component, min_normal_z, cull_backfaces, actor_filter);
    if (!h.hit) return false;
    if (hit) *hit = h;
    return true;
}

bool install_level_collision(Linker& lk, const std::vector<std::string>& levels,
                             std::string* summary, std::string* error,
                             const std::string& cache_file,
                             const std::vector<uint8_t>& cache_key,
                             const std::string& cook_file,
                             CollisionDecodeCost* cost) {
    if (levels.empty()) {
        if (error) *error = "no level packages named";
        return false;
    }
    std::unique_ptr<GeometryCollisionWorld> world(new GeometryCollisionWorld());
    std::string err;
    actor_collision_reset();
    actor_collision_bind(lk);
    const bool loaded = cook_file.empty() && !cache_file.empty() &&
        world->geometry.load_cooked(cache_file, lk, cache_key, &err, cost);
    const std::string cache_status = loaded ? "cooked " + cache_file :
        "build fallback (" + (err.empty() ? std::string("cache absent/disabled") : err) + ")";
    const double t_build = perf::now_us() / 1000.0;
    if (!loaded && !world->geometry.build(lk, levels, &err)) {
        if (error) *error = err.empty() ? "collision build failed" : err;
        return false;
    }
    if (cost) cost->build_us = uint64_t((perf::now_us() / 1000.0 - t_build) * 1000.0);
    if (!loaded) world->geometry.finalize();
    if (!cook_file.empty()) {
        CollisionGeometry check;
        if (!world->geometry.save_cooked(cook_file, lk, cache_key, &err) ||
            !check.load_cooked(cook_file, lk, cache_key, &err) ||
            !world->geometry.byte_identical(check, &err)) {
            if (error) *error = "collision cook proof: " + err;
            return false;
        }
    }
    const CollisionStats& s = world->geometry.stats();
    g_level_forest.reset();
    g_level_world = std::move(world);
    g_level_names = levels;
    set_collision_world(g_level_world.get());
    if (summary) {
        char line[512];
        std::snprintf(line, sizeof line,
                      "collision: %llu triangles (%llu bsp, %llu brush, %llu mesh, %llu convex), "
                      "%llu BVH nodes, %.2f MB",
                      (unsigned long long)s.triangles, (unsigned long long)s.bsp_triangles,
                      (unsigned long long)s.brush_triangles, (unsigned long long)s.mesh_triangles,
                      (unsigned long long)s.convex_triangles, (unsigned long long)s.bvh_nodes,
                      double(s.bytes) / (1024.0 * 1024.0));
        *summary = std::string(line) + "; path " + cache_status;
        if (!cook_file.empty()) *summary += "; cook byte-identity PASS " + cook_file;
    }
    return true;
}

void set_level_collision_world(std::unique_ptr<LevelCollisionWorld> world) {
    g_level_world.reset(); g_level_names.clear();
    g_level_forest=std::move(world);set_collision_world(g_level_forest.get());
}
LevelCollisionWorld* level_collision_world() { return g_level_forest.get(); }

bool add_level_collision(Linker& lk, const std::string& level, std::string* error) {
    if (g_level_forest) return g_level_forest->add(lk,level,error);
    if (!g_level_world) return true; // initial startup builds the full set once
    if (std::find(g_level_names.begin(), g_level_names.end(), level) != g_level_names.end()) return true;
    if (!g_level_world->geometry.append_level(lk, level, error)) return false;
    g_level_names.push_back(level);
    return true;
}

void uninstall_level_collision() {
    if (g_collision == g_level_forest.get()) set_collision_world(nullptr);
    g_level_forest.reset();
    if (g_collision == g_level_world.get()) set_collision_world(nullptr);
    g_level_world.reset();
    g_level_names.clear();
    actor_collision_reset();
}

Vec3 brake_walking_velocity(Vec3 velocity, float dt, float friction) {
    // sub_82676888: 30-ms substeps, twice friction, time-weighted
    // post-step velocity, then exact stop below squared speed 100.
    // Constants read from the original guest image; no turn-angle tolerance.
    if (dt <= 0.f) return velocity;
    const Vec3 original = velocity;
    Vec3 average{};
    float remaining = dt;
    while (remaining > 0.f) {
        const float step = std::min(remaining, .03f);
        remaining -= step;
        velocity = vsub(velocity, vmul(vmul(vmul(velocity, 2.f), step), friction));
        if (vdot(velocity, original) > 0.f)
            average = vadd(average, vmul(vmul(velocity, step), 1.f / dt));
    }
    if (vdot(average, original) < 0.f || vdot(average, average) < 100.f) return {};
    return average;
}

void set_pawn_native_braking(Object* pawn, bool enabled) {
    if (pawn) g_pawn_info[pawn].native_braking = enabled;
}

Rot3 kynapse_rotation_steps(Rot3 rate, float dt, bool allowed, bool forced) {
    if (!allowed && !forced) return {};
    auto step = [&](int32_t axis) {
        const float amount = std::clamp(float(axis) * dt, 0.f, 65536.f);
        return int32_t(forced ? amount : amount + 0.5f);
    };
    return {step(rate.pitch), step(rate.yaw), step(rate.roll)};
}

int32_t kynapse_rotation_axis(int32_t current, int32_t desired, int32_t step) {
    return uint16_t(uint16_t(current) + std::clamp(rot_delta(uint16_t(current), uint16_t(desired)), -step, step));
}

void tick_desired_rotation(World& w, Object* pawn, float dt) {
    if (!pawn || !w.get_bool(pawn, "bDesiredRotationSet")) return;
    const Rot3 cur = w.get_rot(pawn, "Rotation");
    const Rot3 want = w.get_rot(pawn, "DesiredRotation");
    const Rot3 rate = w.get_rot(pawn, "RotationRate");
    Rot3 next = cur;
    const bool kynapse = pawn_movement_info(pawn).kynapse_rotation;
    if (kynapse) {
        const bool forced = w.get_bool(pawn, "bForceDesiredRotation");
        const auto steps = kynapse_rotation_steps(rate, dt, w.get_object(pawn, "Controller") != nullptr, forced);
        next = {kynapse_rotation_axis(cur.pitch, want.pitch, steps.pitch),
                kynapse_rotation_axis(cur.yaw, want.yaw, steps.yaw),
                kynapse_rotation_axis(cur.roll, want.roll, steps.roll)};
    } else {
        next.pitch = rot_move(cur.pitch, rot_delta(cur.pitch, want.pitch),
                              std::fabs(float(rate.pitch)) * dt);
        next.yaw = rot_move(cur.yaw, rot_delta(cur.yaw, want.yaw), std::fabs(float(rate.yaw)) * dt);
        next.roll = rot_move(cur.roll, rot_delta(cur.roll, want.roll),
                             std::fabs(float(rate.roll)) * dt);
    }
    if (next.pitch != cur.pitch || next.yaw != cur.yaw || next.roll != cur.roll)
        w.set_rot(pawn, "Rotation", next);
    const bool reached = kynapse ?
        !rot_delta(next.pitch, want.pitch) && !rot_delta(next.yaw, want.yaw) && !rot_delta(next.roll, want.roll) :
        next.pitch == want.pitch && next.yaw == want.yaw && next.roll == want.roll;
    if (reached) {
        w.set_bool(pawn, "bDesiredRotationSet", false);
        if (w.get_bool(pawn, "bUnlockWhenReached")) w.set_bool(pawn, "bLockDesiredRotation", false);
    }
}

float tick_pawn(World& w, Object* pawn, float dt) {
    if (!pawn || !pawn->props || dt <= 0.f) return 0.f;
    const uint8_t physics = w.get_byte(pawn, "Physics");
    if (physics != PHYS_Walking && physics != PHYS_Falling) return 0.f;
    const PawnShape shape = pawn_shape(w, pawn);
    ++g_move_tick;

    PawnMovementInfo& info = g_pawn_info[pawn];
    info.wall_hits = 0;

    float moved = 0.f;
    if (physics == PHYS_Falling) {
        perf::Zone z(perf::kPhysWalk);
        moved = phys_falling(w, pawn, dt, shape, &info);
    } else {
        perf::Zone z(perf::kPhysWalk);
        moved = phys_walking(w, pawn, dt, shape, &info);
    }
    {
        perf::Zone z(perf::kRotate);
        tick_desired_rotation(w, pawn, dt);
    }
    tick_actor_collision(w, pawn);
    return moved;
}

bool place_pawn_on_floor(World& w, Object* pawn) {
    CollisionWorld* cw = movement_collision();
    if (!cw || !pawn || !pawn->props) return false;
    const PawnShape shape = pawn_shape(w, pawn);
    const Vec3 loc = w.get_vec(pawn, "Location");
    // Start just above the feet: a checkpoint restore can put the box a unit or
    // two into the floor, where a downward sweep from the centre returns the
    // start point (t=0) instead of the floor surface. Two units is still well
    // inside the old 200-unit search below.
    const Vec3 start{loc.x, loc.y, loc.z + 2.f};
    const Vec3 end{loc.x, loc.y, loc.z - (shape.half_height + 200.f)};
    const float walkable = walkable_floor_z(w, pawn);
    SweepHit hit;
    if (!cw->line_trace(start, end, pawn_extent(shape), &hit, nullptr, walkable, true)) return false;
    if (hit.normal.z < walkable) return false;
    const float max_step = max_step_height(w, pawn);
    if (hit.location.z > loc.z + max_step + 0.05f) return false;
    w.set_vec(pawn, "Location", hit.location);
    set_floor(w, pawn, shape, hit);
    PawnMovementInfo& info = g_pawn_info[pawn];
    info.on_floor = true;
    info.floor_normal = hit.normal;
    return true;
}

void set_pawn_kynapse_rotation(Object* pawn, bool enabled) {
    if (pawn) g_pawn_info[pawn].kynapse_rotation = enabled;
}

void forget_pawn_movement(const Object* pawn) { g_pawn_info.erase(pawn); }

void set_pawn_use_desired_speed(Object* pawn, bool enabled) {
    if (pawn) g_pawn_info[pawn].use_desired_speed = enabled;
}

const PawnMovementInfo& pawn_movement_info(const Object* pawn) {
    static const PawnMovementInfo kNone;
    auto it = g_pawn_info.find(pawn);
    return it == g_pawn_info.end() ? kNone : it->second;
}

std::string movement_pose_suffix(const Object* pawn) {
    auto it = g_pawn_info.find(pawn);
    if (it == g_pawn_info.end()) return {};
    const PawnMovementInfo& m = it->second;
    char line[256];
    std::snprintf(line, sizeof line,
                  " floor (%.3f, %.3f, %.3f) onfloor %d wall (%.3f, %.3f, %.3f) wallhits %d "
                  "lands %d",
                  double(m.floor_normal.x), double(m.floor_normal.y), double(m.floor_normal.z),
                  m.on_floor ? 1 : 0, double(m.last_wall_normal.x), double(m.last_wall_normal.y),
                  double(m.last_wall_normal.z), m.wall_hit_total, m.landings);
    return line;
}


void remove_level_collision(const std::string& level, const std::unordered_set<Object*>& removed) {
    if (g_level_forest) g_level_forest->drop(level);
    if (g_level_world) g_level_world->geometry.remove_objects(removed);
    g_level_names.erase(std::remove(g_level_names.begin(), g_level_names.end(), level), g_level_names.end());
    for (auto it = g_pawn_info.begin(); it != g_pawn_info.end(); ) {
        if (removed.count(const_cast<Object*>(it->first))) it = g_pawn_info.erase(it);
        else {
            if (removed.count(it->second.last_wall_actor)) it->second.last_wall_actor = nullptr;
            ++it;
        }
    }
}

bool anim_notify_slide_to_target(World& w, Object* pawn, Object* notify, Vec3 sampled, float duration) {
    if (!pawn || !w.is_live(pawn) || !notify) return false;
    Object* controller = w.get_object(pawn, "Controller");
    Class* player_class = w.linker().find_class("Engine.PlayerController");
    if (!controller || !player_class || !controller->is_a(player_class)) return false;
    Class* pawn_class = w.pawn_class();
    auto query = [&](const char* name, const Vec3* direction) {
        Object* result = nullptr;
        w.event_parms(controller, name, [&](Function* fn, uint8_t* parms) {
            for (Property* p : fn->own_props)
                if (direction && (p->prop_flags & CPF_Parm) && !(p->prop_flags & CPF_ReturnParm) &&
                    p->pk == PropKind::Struct)
                    std::memcpy(parms + p->offset, direction, sizeof *direction);
        }, [&](Function* fn, const uint8_t* parms) {
            if (fn->return_prop && fn->return_prop->pk == PropKind::Object)
                std::memcpy(&result, parms + fn->return_prop->offset, sizeof result);
        });
        return result && w.is_live(result) ? result : nullptr;
    };
    Object* target = w.get_object(controller, "TargetingActor");
    if (target && !w.is_live(target)) target = nullptr;
    if (!target) target = query("getFacingSlideTarget", nullptr);
    if (!target) {
        Vec3 input{0, 0, 0};
        w.event_parms(controller, "getInputVectorSlideToTarget", {}, [&](Function* fn, const uint8_t* parms) {
            if (fn->return_prop) std::memcpy(&input, parms + fn->return_prop->offset, sizeof input);
        });
        if (vlen(input) <= 0.f) {
            float x[3], y[3], z[3];
            const Rot3 r = w.get_rot(pawn, "Rotation");
            collision_rot_axes(r.pitch, r.yaw, r.roll, x, y, z);
            input = Vec3{x[0], x[1], x[2]};
        }
        const float size = vlen(input);
        if (size > 0.f) input = vmul(input, 1.f / size);
        target = query("getNPCInInputCone", &input);
        if (!target) target = query("getBKActorInInputCone", &input);
        if (target)
            w.event_parms(controller, "setFacingSlideTarget", [&](Function* fn, uint8_t* parms) {
                for (Property* p : fn->own_props)
                    if ((p->prop_flags & CPF_Parm) && p->pk == PropKind::Object)
                        std::memcpy(parms + p->offset, &target, sizeof target);
            });
    }
    if (!target) return false;
    const Vec3 d = vsub(w.get_vec(target, "Location"), w.get_vec(pawn, "Location"));
    const float size = vlen(d);
    const Vec3 dir = size > 1e-8f ? vmul(d, 1.f / size) : Vec3{0, 0, 0};
    // The pawn path clears both cylinders; for another actor only Alice's.
    float clearance = pawn_shape(w, pawn).radius;
    if (pawn_class && target->is_a(pawn_class)) clearance += pawn_shape(w, target).radius;
    const Vec3 gap = vsub(d, vmul(dir, clearance));
    const float gap_size = vlen(gap);
    const float max_distance = w.get_float(notify, "MaxDistance");
    if (w.get_bool(notify, "bDistanceLimit") &&
        (gap_size > max_distance || gap_size < w.get_float(notify, "MinDistance"))) return false;
    const Vec3 displacement = w.get_bool(notify, "bSlideToMaxDistance") || gap_size > max_distance
        ? vmul(dir, max_distance) : vsub(gap, vmul(dir, vlen(sampled)));
    w.set_bool(pawn, "bSlidingToTarget", true);
    if (duration > 0.f && (displacement.x != 0.f || displacement.y != 0.f || displacement.z != 0.f)) {
        w.set_float(pawn, "SlideToTargetDuration", duration);
        w.set_float(pawn, "SlideToTargetTimeAccumulated", 0.f);
        w.set_vec(pawn, "SlideToTargetDeltaPos", displacement);
        w.set_vec(pawn, "SlideToTargetDeltaVel", vmul(displacement, 1.f / duration));
    }
    return true;
}

}  // namespace amr
