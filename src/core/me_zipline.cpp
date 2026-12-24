#include "me_zipline.h"

#include "me_parkour.h"

#include <algorithm>
#include <cmath>

#include "detmath.h"

namespace amr {
namespace {
Vec3 difference(Vec3 a, Vec3 b) {
    return {a.x-b.x, a.y-b.y, a.z-b.z};
}
Vec3 scale(Vec3 a, float s) {
    return {a.x*s, a.y*s, a.z*s};
}
float dot(Vec3 a, Vec3 b) {
    return a.x*b.x + a.y*b.y + a.z*b.z;
}
}  // namespace

MeZiplineStep me_zipline_step(const Vec3* points, int count, float param, Vec3 hands,
                              Vec3 v, float dt, float gravity, float min_speed, float min_accel) {
    // TdMove_ZipLine, 0x01209400. Integrate the vertical contribution
    // before calculating the travel radius. A chord can span several
    // spline segments, including the short ones near a curved end.
    if (!points || count < 2 || !(dt > 0) || !(param >= 0 && param < float(count - 1))) return {};
    const float prior2 = dot(v, v);
    if (prior2 > 1.e-8f) v.z += std::fabs(v.z / detmath::sqrt(prior2)) * gravity * dt;
    const float radius = std::max(min_speed, detmath::sqrt(dot(v, v))) * dt;
    for (int i = int(param) + 1; i < count; ++i) {
        const auto to_end = difference(points[i], hands);
        if (dot(to_end, to_end) < radius*radius) continue;
        const auto segment = difference(points[i], points[i-1]);
        const float length2 = dot(segment, segment);
        if (length2 < 1.e-8f) continue;
        const auto d = scale(segment, 1.f / detmath::sqrt(length2));
        const auto correction = difference(to_end, scale(d, dot(d, to_end)));
        const float along = detmath::sqrt(std::max(0.f, radius*radius - dot(correction, correction)));
        const Vec3 delta{correction.x + d.x*along, correction.y + d.y*along, correction.z + d.z*along};
        const float dist = detmath::sqrt(dot(delta, delta));
        const auto direction = dist > 1.e-8f ? scale(delta, 1.f/dist) : d;
        const auto acceleration = scale(direction, std::max(min_accel, std::fabs(gravity * direction.z)));
        return {dist < min_speed*dt ? scale(direction, min_speed) : scale(delta, 1.f/dt),
                acceleration, direction, true};
    }
    return {};
}

Vec3 me_zipline_flight(const MeZiplineStep& step, float dt, float friction, float air_speed,
                       float acceleration, bool precise) {
    // PHYS_Flying applies its turning term and fluid drag separately
    // (0x012b3abd..0x012b3c65). The returned speed is capped in 3D.
    const float f = .5f * friction;
    auto component = [&](float v, float a) {
        const float turned = precise ? v : v - ((v * dt) * f) * .1f;
        return turned * (1.f - dt * f) + a * dt;
    };
    const auto v = step.velocity;
    auto a = step.acceleration;
    if (!precise && dot(a, a) > acceleration*acceleration) a = scale(me_safe_normal(a), acceleration);  // 0x012b3925
    const Vec3 result{component(v.x, a.x), component(v.y, a.y), component(v.z, a.z)};
    return dot(result, result) > air_speed*air_speed ? scale(me_safe_normal(result), air_speed) : result;
}

}  // namespace amr
