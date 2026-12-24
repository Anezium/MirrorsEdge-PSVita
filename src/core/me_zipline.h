#pragma once

#include "vm.h"

namespace amr {

// Pre-physics result at the hands. The look-ahead sweep uses this direction
// before flying applies drag and acceleration to the body.
struct MeZiplineStep {
    Vec3 velocity{}, acceleration{}, direction{};
    bool on_cable = false;
};

MeZiplineStep me_zipline_step(const Vec3* points, int count, float param, Vec3 hands,
                              Vec3 velocity, float dt, double gravity, float min_speed, float min_accel);
// ATdPawn::CalcVelocity (0x012b3050) as APawn::physFlying (0x00f00c30) calls it: every flight of a move.
// A precise move does not lose the turning term, nor has its acceleration limited.
Vec3 me_zipline_flight(const MeZiplineStep& step, float dt, float friction, float air_speed,
                       float acceleration = 1.e18f, bool precise = false);

}  // namespace amr
