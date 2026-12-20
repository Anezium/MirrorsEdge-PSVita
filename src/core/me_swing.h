#pragma once

#include "actor_collision.h"

namespace amr {

// TdMove_Swing stores radians and radians per second on the move instance.
struct MeSwingArc {
    float angle, velocity;
    void advance(float dt, float limit, int hint, bool interpolating);
};

Vec3 me_swing_position(Vec3 pivot, Vec3 direction, float length, float angle);
float me_swing_angle(Vec3 pivot, Vec3 direction, Vec3 location);
Vec3 me_swing_transfer_velocity(Vec3 delta, float speed, float vertical, float gravity, float dt);

void me_finish_swing(World& w, Object* move);

void me_advance_swing(World& w, Object* pawn, const ActorShape& body, Object* move, float dt);

void register_me_swing_natives(Vm& vm);
}  // namespace amr
