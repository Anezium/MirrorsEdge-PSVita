// Pawn movement on the host: the part of APawn's native physics tick that the
// cooked script cannot run, now against the level collision world.
//
// The cooked script computes the acceleration: PlayerController.PlayerWalking.
// PlayerMove builds `newAccel` from PlayerInput.aForward/aStrafe and the pawn's
// rotation, normalizes it and scales it by Pawn.AccelRate; ProcessMove writes
// Pawn.Acceleration. The C++ pawn tick then reproduces APawn::physWalking /
// APawn::physFalling (Engine/Src/UnPhysic.cpp, see docs/UE3_COMPATIBILITY_MATRIX
// .md): integrate Acceleration into Velocity, clamp the horizontal speed to
// GroundSpeed, apply physics-volume friction, sweep the move against the level
// collision, step up MaxStepHeight, slide along walls, follow a walkable floor
// (WalkableFloorZ), and fall with the world's gravity until Landed.
//
// The pawn cylinder (CylinderComponent CollisionRadius/CollisionHeight, 34/78
// in the cooked CDOs) is approximated by an axis-aligned box extent
// (radius, radius, height) around the pawn's Location, which is the primitive
// CollisionGeometry implements (docs/COLLISION.md).
#pragma once

#include <string>
#include <vector>

#include "collision.h"
#include "vm.h"

namespace amr {

class World;
class Linker;

// One collision world query result. `location` is the centre of the swept box
// at the contact, as CollisionHit defines it.
using SweepHit = CollisionHit;

// The seam the pawn physics and the Actor trace natives share.
class CollisionWorld {
public:
    virtual ~CollisionWorld() = default;
    // A cylinder of Radius/HalfHeight, approximated by the box extent
    // (Radius, Radius, HalfHeight), swept from Start to End. Returns true when
    // something blocks the move. `hit` receives the contact.
    virtual bool sweep_cylinder(const Vec3& start, const Vec3& end, float radius, float half_height,
                                SweepHit* hit) = 0;
    // The same query with an explicit box extent, for the trace natives.
    // `only_component` limits the hit to triangles owned by that component;
    // `min_normal_z` rejects surfaces below a normal Z (the floor query).
    virtual bool line_trace(const Vec3& start, const Vec3& end, const Vec3& extent, SweepHit* hit,
                            const Object* only_component = nullptr,
                            float min_normal_z = -2.0f,
                            bool cull_backfaces = false) = 0;
    virtual const CollisionStats& stats() const = 0;
    // True when `p` is inside this world's geometry bounds (the startup level
    // test the pawn uses before falling through to the streamed levels).
    virtual bool contains(const Vec3& p, float margin) const {
        (void)p;
        (void)margin;
        return true;
    }
};

// A CollisionWorld over a CollisionGeometry. The level build and the unit
// tests both use it; add triangles/boxes to `geometry`, then finalize() (or let
// install_level_collision/build do it).
class GeometryCollisionWorld : public CollisionWorld {
public:
    CollisionGeometry geometry;
    bool sweep_cylinder(const Vec3& start, const Vec3& end, float radius, float half_height,
                        SweepHit* hit) override;
    bool line_trace(const Vec3& start, const Vec3& end, const Vec3& extent, SweepHit* hit,
                    const Object* only_component = nullptr, float min_normal_z = -2.0f,
                    bool cull_backfaces = false) override;
    const CollisionStats& stats() const override { return geometry.stats(); }
    bool contains(const Vec3& p, float margin) const override {
        return geometry.contains(p, margin);
    }
};

void set_collision_world(CollisionWorld* world);
// The world the trace natives query: every level loaded so far (the scenario
// and the streaming hook rebuild it as streamed levels join).
CollisionWorld* collision_world();
// The world the pawn physics walks on: the startup level set the scenario
// installed first. Streamed levels keep their own geometry for traces but do
// not move the walking surface (their furniture overlaps the start room in
// this build; docs/COLLISION.md has the measured counts).
CollisionWorld* movement_collision();
// The pawn's world at `loc`: the startup level inside its bounds, the full
// loaded-level world once the pawn leaves it (the streamed floors below the
// hallway's edge).
CollisionWorld* movement_collision_for(const Vec3& loc);

// Builds the level collision (docs/COLLISION.md) for `levels`, installs it as
// the movement world and writes a one-line count/structure/timing summary.
// Returns false with *error when the geometry is unusable; the pawn physics
// then falls back to the old walking plane.
bool install_level_collision(Linker& lk, const std::vector<std::string>& levels,
                             std::string* summary, std::string* error);
// The startup level set the pawn walks on. The scenario calls this with
// `opt.levels` before the (possibly larger, streamed) trace world is built;
// install_level_collision then keeps this subset as the movement world.
void set_collision_startup_levels(const std::vector<std::string>& levels);
// Route presets that walk out of the startup set: the pawn's walking world
// becomes the installed trace world (every level loaded so far), so the floor
// of a joined streamed sublevel is walkable. Frees the startup-only world; the
// default and plain input runs never call this.
void use_loaded_levels_for_movement();
// Rebuilds the installed world from a larger level set (a streamed level has
// joined). Not wired to the streaming hook until that module exists.
bool add_level_collision(Linker& lk, const std::string& level, std::string* error);
void uninstall_level_collision();

// PHYS_Walking / PHYS_Falling values from Engine.Actor's EPhysics.
constexpr uint8_t PHYS_None = 0;
constexpr uint8_t PHYS_Walking = 1;
constexpr uint8_t PHYS_Falling = 2;
constexpr uint8_t PHYS_Swimming = 3;

// Cooked defaults, read from the packages' CDOs when the pawn has them:
// Engine.Pawn MaxStepHeight 35, WalkableFloorZ 0.7, Engine.PhysicsVolume
// GroundFriction 8 / TerminalVelocity 3500 / AirControl 0.05 and
// Engine.WorldInfo DefaultGravityZ -750. The level has no PhysicsVolume actor,
// so the DefaultPhysicsVolume values are the cooked CDO's.
constexpr float kDefaultGroundFriction = 8.0f;
constexpr float kDefaultMaxStepHeight = 35.0f;
constexpr float kDefaultWalkableFloorZ = 0.7f;
constexpr float kDefaultGravityZ = -750.0f;
constexpr float kDefaultTerminalVelocity = 3500.0f;
constexpr float kDefaultAirControl = 0.05f;
constexpr float kDefaultCollisionRadius = 34.0f;
constexpr float kDefaultCollisionHalfHeight = 78.0f;

// One APawn physics step. PHYS_Walking integrates Velocity from Acceleration,
// moves with step-up and wall sliding, follows the floor and switches to
// PHYS_Falling when no walkable floor is below; PHYS_Falling adds gravity,
// sweeps the move, lands on a walkable floor and fires Landed. HitWall fires
// when a wall blocks the move, Bump when a blocking pawn is hit. Returns the
// distance moved.
float tick_pawn(World& world, Object* pawn, float dt);

// Rotation interpolation alone, also used by the SetDesiredRotation tests.
void tick_desired_rotation(World& world, Object* pawn, float dt);

// Initial placement: drops the pawn onto the walkable floor below it (a trace
// of CollisionHeight + 200 units) and snaps its centre to CollisionHeight above
// the floor. Writes Location, Floor, Base and the movement state; no Landed.
bool place_pawn_on_floor(World& world, Object* pawn);

// The floor and wall state the last tick produced, for the pose line and the
// unit tests.
struct PawnMovementInfo {
    Vec3 floor_normal{0.f, 0.f, 1.f};
    bool on_floor = false;
    int wall_hits = 0;       // this tick
    int wall_hit_total = 0;
    Vec3 last_wall_normal{0.f, 0.f, 0.f};
    Object* last_wall_actor = nullptr;
    int landings = 0;
    int falling_ticks = 0;
};
const PawnMovementInfo& pawn_movement_info(const Object* pawn);

// " floor (x, y, z) onfloor 1 wall (x, y, z) wallhits 3 lands 1" appended to
// the scenario's pose line; empty when no tick has measured this pawn.
std::string movement_pose_suffix(const Object* pawn);

}  // namespace amr
