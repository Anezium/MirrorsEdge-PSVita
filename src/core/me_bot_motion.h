#pragma once

#include <algorithm>
#include <cmath>

#include "ue_math.h"
#include "vm.h"

namespace amr {

// ATdBotPawn updates angular speed at 300 Hz, separately from the forward
// acceleration, which uses the pawn's whole script tick. The tuning values
// below come from the live pawn (an AI template can change them).
struct MeBotTurn {
    int max_speed, angle_degrees, min_accel, max_accel, accel_range, friction;
    int speed, delta;
    float remaining;

    // 01234FE0, 012351E0. CVTSS2SI uses round-to-nearest-even.
    static int nearest(float f) { return static_cast<int>(std::nearbyint(f)); }
    static int yaw_of(Vec3 v) {
        return nearest(detmath::atan2(v.y, v.x) * (65535.f / (2.f * 3.1415926535897932f)));
    }
    static int wrap(int yaw) { return int((unsigned(yaw) + 32768u) & 65535u) - 32768; }

    int advance(int yaw, int target, float dt) {
        constexpr float step = 1.f / 300.f;
        const float span = std::max(1, angle_degrees) * (65536.f / 360.f);
        const int angle = nearest(span);
        remaining += dt;
        while (remaining >= step) {
            remaining -= step;
            const int error = wrap(target - yaw);
            const int offset = std::abs(error);
            const float ratio = float(offset) / angle;
            int desired = nearest(max_speed * std::clamp(ratio * ratio, .1f, 1.f));
            if (offset > angle) {
                const float extra = float(offset - angle) / (2.f * span);
                desired += nearest(2.f * max_speed * std::min(extra * extra, 1.f));
            }
            if (error < 0) desired = -desired;
            const int diff = desired - speed;
            const float gain = std::min(1.f, float(std::abs(diff)) / std::max(1, accel_range));
            const int limit = nearest((min_accel + (max_accel - min_accel) * gain) * step);
            speed += std::clamp(diff, -limit, limit);
            if ((speed < 0) != (desired < 0)) speed = nearest(speed * .97f);
            // The PC compares the signed step with the *absolute* error.
            // Quantise through the same 14-bit sine table as Rotator.Vector.
            const int increment = nearest(speed * step);
            const int applied = increment > offset ? error : increment;
            delta = friction * applied;
            yaw = wrap((yaw + applied) & ~3);
        }
        return yaw;
    }
};

struct MeBotStride {
    float walk, run, stand_to_walk, walk_to_run, run_to_walk;
    bool walking, slow, momentum;

    // 01235300. Steering damps the component perpendicular to travel.
    Vec3 acceleration(Vec3 direction, Vec3 velocity, int turn, float dt) const {
        if (!(dt >= 1.e-6f)) return {};
        const float v = direction.x*velocity.x + direction.y*velocity.y + direction.z*velocity.z;
        const float angle = std::abs(turn) < 200 ? 0.f : float(std::abs(turn));
        const float target = slow ? .7f * walk : walking ? walk :
            300.f + (1.f - angle * (1.f / 1400.f)) * (run - 300.f);
        const bool start = walking && v <= walk;
        const float duration = start ? stand_to_walk : (v > walk ? run_to_walk : walk_to_run);
        const float max_change = duration > 0.f ? std::max(0.f, (start ? walk : run - walk) / duration * dt)
                                                 : std::fabs(target - v);
        const float next = v + std::clamp(target - v, -max_change, max_change);
        const float forward = (next - v) / dt + .8f * v;
        const float k = walking && v <= walk + 50.f ? (momentum ? .035f : .07f) : 1.f;
        auto axis = [&](float d, float u) { return d * forward - (u - d * v) * k / dt; };
        return {axis(direction.x, velocity.x), axis(direction.y, velocity.y), axis(direction.z, velocity.z)};
    }
};

}  // namespace amr
