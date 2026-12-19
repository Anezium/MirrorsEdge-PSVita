#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "actor_collision.h"

namespace amr {
class MeWorld;

// TdMove_Swing stores radians and radians per second on the move instance.
struct MeSwingArc {
    float angle, velocity;
    void advance(float dt, float limit, int hint, bool interpolating);
};

Vec3 me_swing_position(Vec3 pivot, Vec3 direction, float length, float angle);
float me_swing_angle(Vec3 pivot, Vec3 direction, Vec3 location);
Vec3 me_swing_transfer_velocity(Vec3 delta, float speed, float vertical, float gravity, float dt);

// Only level brushes participate in swing contact. Their bounds survive
// until streaming changes the set of linked packages or collision levels.
class MeSwingVolumes {
public:
    bool check(MeWorld& session, Object* pawn, const ActorShape& body, Object* move, float dt);

private:
    struct Bar {
        Object* volume;
        ActorShape bounds;
    };
    void refresh(MeWorld& session);
    std::vector<Bar> bars_;
    uint64_t revision_ = uint64_t(-1);
    size_t levels_ = 0;
    Object* pawn_ = nullptr;
    Object* contact_ = nullptr;
};

void register_me_swing_natives(Vm& vm);
}  // namespace amr
