#include "vita/npc_cull.h"

#include <algorithm>
#include <cmath>

namespace amr { namespace vita {
namespace {

void set_plane(Frustum* f, int index, const Vec3& normal, const Vec3& point) {
    // Normalise so `radius` is a distance in UE units.
    const float len = std::sqrt(normal.x * normal.x + normal.y * normal.y + normal.z * normal.z);
    const float inv = len > 0.0f ? 1.0f / len : 0.0f;
    const float nx = normal.x * inv, ny = normal.y * inv, nz = normal.z * inv;
    f->plane[index][0] = nx;
    f->plane[index][1] = ny;
    f->plane[index][2] = nz;
    f->plane[index][3] = -(nx * point.x + ny * point.y + nz * point.z);
}

}  // namespace

NpcSphere npc_bind_sphere(const AliceMesh& mesh, float margin, float pad) {
    NpcSphere sphere;
    if (mesh.vertices.empty()) return sphere;
    Vec3 lo = mesh.vertices.front().pos, hi = lo;
    for (const AliceVertex& v : mesh.vertices) {
        lo.x = std::min(lo.x, v.pos.x); lo.y = std::min(lo.y, v.pos.y);
        lo.z = std::min(lo.z, v.pos.z);
        hi.x = std::max(hi.x, v.pos.x); hi.y = std::max(hi.y, v.pos.y);
        hi.z = std::max(hi.z, v.pos.z);
    }
    sphere.center = Vec3{(lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f, (lo.z + hi.z) * 0.5f};
    // Half the box diagonal: every vertex is inside the box, so inside the sphere.
    const float dx = hi.x - lo.x, dy = hi.y - lo.y, dz = hi.z - lo.z;
    const float radius = 0.5f * std::sqrt(dx * dx + dy * dy + dz * dz);
    sphere.radius = radius * (1.0f + margin) + pad;
    return sphere;
}

NpcSphere npc_world_sphere(const NpcSphere& local, const Mat4& actor) {
    NpcSphere world;
    world.center = mat4_point(actor, local.center);
    // Use the largest axis for nonuniform scale. If nested transforms
    // introduce shear, the maximum absolute row sum of A^T A bounds it.
    float max_squared = 0.f;
    for (int i = 0; i < 3; ++i) {
        float sum = 0.f;
        for (int j = 0; j < 3; ++j) {
            const float dot = actor.m[4*i]*actor.m[4*j] + actor.m[4*i+1]*actor.m[4*j+1] +
                              actor.m[4*i+2]*actor.m[4*j+2];
            sum += std::abs(dot);
        }
        max_squared = std::max(max_squared, sum);
    }
    world.radius = local.radius * std::sqrt(max_squared);
    return world;
}

Frustum frustum_from_camera(const Camera& camera, float aspect) {
    Frustum f;
    if (!(aspect > 0.0f)) aspect = 960.0f / 544.0f;
    const float cp = std::cos(camera.pitch), sp = std::sin(camera.pitch);
    const float cy = std::cos(camera.yaw), sy = std::sin(camera.yaw);
    const Vec3 forward{cy * cp, sy * cp, sp};
    const Vec3 right{-sy, cy, 0.0f};
    // up = cross(forward, right), as in camera_view_projection.
    const Vec3 up{forward.y * right.z - forward.z * right.y,
                  forward.z * right.x - forward.x * right.z,
                  forward.x * right.y - forward.y * right.x};
    const Vec3 eye{camera.x, camera.y, camera.z};
    const float half_v = camera.fov_y * 0.5f;
    const float half_h = std::atan(std::tan(half_v) * aspect);
    const float sv = std::sin(half_v), cv = std::cos(half_v);
    const float sh = std::sin(half_h), ch = std::cos(half_h);
    set_plane(&f, 0, forward, Vec3{eye.x + forward.x * camera.znear,
                                   eye.y + forward.y * camera.znear,
                                   eye.z + forward.z * camera.znear});
    const Vec3 back{-forward.x, -forward.y, -forward.z};
    set_plane(&f, 1, back, Vec3{eye.x + forward.x * camera.zfar,
                                eye.y + forward.y * camera.zfar,
                                eye.z + forward.z * camera.zfar});
    set_plane(&f, 2, Vec3{forward.x * sh + right.x * ch, forward.y * sh + right.y * ch,
                          forward.z * sh + right.z * ch}, eye);
    set_plane(&f, 3, Vec3{forward.x * sh - right.x * ch, forward.y * sh - right.y * ch,
                          forward.z * sh - right.z * ch}, eye);
    set_plane(&f, 4, Vec3{forward.x * sv + up.x * cv, forward.y * sv + up.y * cv,
                          forward.z * sv + up.z * cv}, eye);
    set_plane(&f, 5, Vec3{forward.x * sv - up.x * cv, forward.y * sv - up.y * cv,
                          forward.z * sv - up.z * cv}, eye);
    return f;
}

bool sphere_in_frustum(const Frustum& frustum, const Vec3& center, float radius) {
    for (int i = 0; i < 6; ++i) {
        const float* p = frustum.plane[i];
        const float distance = p[0] * center.x + p[1] * center.y + p[2] * center.z + p[3];
        // Strictly behind one plane by more than the radius: no part is visible.
        if (distance < -radius) return false;
    }
    return true;
}

} }  // namespace amr::vita
