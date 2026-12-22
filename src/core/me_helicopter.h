#pragma once

#include "world.h"

namespace amr {
class Vm;

// The flight state of ATdVehicle_Helicopter. advance() is one step of the native routine
// (GOG 01230990): it aims at `wanted` and turns one side of the aircraft to `aim`.
struct MeHelicopterFlight {
    Vec3 location{}, velocity{}, acceleration{}, wanted{}, aim{};
    Rot3 rotation{}, spin{}, noise{};
    float max_acceleration = 1000.f, force = 500.f, max_velocity = 2000.f;
    uint8_t side = 0;  // EHelicopterSide: 0 and 1 are the two doors, 4 is the nearer one.
    bool hovering = false;

    // The new position is offered to `place`, which returns where the aircraft really is.
    template<class Place>
    void advance(float dt, Place place) {
        const Vec3 before = velocity;
        location = place(translate(dt));
        turn(before, dt);
    }

private:
    Vec3 translate(float dt);
    void turn(Vec3 before, float dt);
};

// TickSpecial of the helicopter (0122FB80): it flies in PHYS_None, after its state code.
void me_tick_helicopter(World& w, Object* vehicle, float dt);
}  // namespace amr
