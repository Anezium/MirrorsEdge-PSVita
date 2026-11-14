// Pawn movement on the host: the small part of APawn's physics tick this
// runtime can run without a collision world.
//
// The cooked script computes the acceleration: PlayerController.PlayerWalking.
// PlayerMove builds `newAccel` from PlayerInput.aForward/aStrafe and the pawn's
// rotation, normalizes it and scales it by Pawn.AccelRate; ProcessMove writes
// Pawn.Acceleration. The C++ pawn tick then integrates that into Velocity and
// Location, clamps the horizontal speed to Pawn.GroundSpeed, applies the
// physics volume's GroundFriction when no acceleration is set, and turns the
// pawn towards DesiredRotation at RotationRate.
//
// There is no collision geometry in this runtime. The walking plane is the Z
// of the pawn's start location: no gravity, no falling, no floor test. The one
// seam a future collision world fills is `sweep_pawn`: a cylinder sweep called
// once per move; while no CollisionWorld is installed it never blocks.
#pragma once

#include "vm.h"

namespace amr {

class World;

// The seam for the level collision work: a cylinder of Radius/HalfHeight swept
// from Start to End. Returns true when something blocks the move, with the hit
// location/normal and the actor that was hit. Implemented by the future
// collision world; `nullptr` means "no geometry, nothing blocks".
class CollisionWorld {
public:
    virtual ~CollisionWorld() = default;
    virtual bool sweep_cylinder(const Vec3& start, const Vec3& end, float radius, float half_height,
                                Vec3* hit_location, Vec3* hit_normal, Object** hit_actor) = 0;
};

void set_collision_world(CollisionWorld* world);
CollisionWorld* collision_world();

// PHYS_Walking / PHYS_Falling values from Engine.Actor's EPhysics.
constexpr uint8_t PHYS_None = 0;
constexpr uint8_t PHYS_Walking = 1;
constexpr uint8_t PHYS_Falling = 2;
constexpr uint8_t PHYS_Swimming = 3;

// The ground friction the engine reads from the physics volume
// (Engine.PhysicsVolume.GroundFriction, 8 in the cooked CDO). The level has no
// PhysicsVolume actor; the default value is used.
constexpr float kDefaultGroundFriction = 8.0f;

// One APawn physics step: PHYS_Walking integrates Velocity from Acceleration
// and moves on the walking plane; PHYS_Falling keeps the pawn on the same plane
// (logged as a runtime divergence). Also interpolates Rotation towards
// DesiredRotation. Returns the distance moved.
float tick_pawn(World& world, Object* pawn, float dt);

// Rotation interpolation alone, also used by the SetDesiredRotation tests.
void tick_desired_rotation(World& world, Object* pawn, float dt);

}  // namespace amr
