#pragma once

// ALC3 disk records and host-only cook input. All disk references are indices.
#include "collision.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace amr {
template <int Stride>
inline Vec3 transform_collision_point(const float* m, const Vec3& scale, const Vec3& p) {
    const float x = p.x * scale.x, y = p.y * scale.y, z = p.z * scale.z;
    return {x * m[0] + y * m[Stride] + z * m[2 * Stride] + m[3 * Stride],
            x * m[1] + y * m[Stride + 1] + z * m[2 * Stride + 1] + m[3 * Stride + 1],
            x * m[2] + y * m[Stride + 2] + z * m[2 * Stride + 2] + m[3 * Stride + 2]};
}

namespace alc3 {
constexpr uint32_t kHeader = 160;
constexpr uint32_t kCornerHashOffset = 120;
constexpr uint32_t kCountShift = 29;
constexpr uint32_t kIndexMask = (1u << kCountShift) - 1;
constexpr uint32_t kTriangleLimit = 1u << 24;
constexpr uint32_t kMeshLimit = 1u << 16;
constexpr uint32_t kIdentity = 0x80000000u;
constexpr uint32_t kNoGroup = UINT32_MAX;
constexpr uint32_t kSources = uint8_t(CollisionSource::Synthetic) + 1;
struct Box { Vec3 lo, hi; };
struct Node {
    Box box;
    uint32_t link;
    uint32_t index() const { return link & kIndexMask; }
    uint32_t count() const { return link >> kCountShift; }
};
struct Triangle { uint16_t vertex[3], ordinal; uint8_t source, reserved; };
struct Mesh {
    uint8_t hash[16];
    uint32_t vertex, vertices, triangle, triangles, node, nodes;
};
struct Instance {
    Box box;
    float matrix[12];
    Vec3 scale;
    uint32_t mesh_flags, first_id, rank;
    uint32_t groups[kSources];
    bool identity() const { return (mesh_flags & kIdentity) != 0; }
    uint32_t mesh() const { return mesh_flags & ~kIdentity; }
    Vec3 world(const Vec3& p) const {
        return identity() ? p : transform_collision_point<3>(matrix, scale, p);
    }
    Box project(const Box& box) const;
};
static_assert(sizeof(Box) == 24 && sizeof(Node) == 28 && sizeof(Triangle) == 10 &&
              sizeof(Mesh) == 40 && sizeof(Instance) == 128, "ALC3 disk ABI");

inline Box Instance::project(const Box& box) const {
    if (identity()) return box;
    // Endpoint form of center +/- |A| * half extent. Select the minimizing
    // and maximizing corner per world axis and evaluate in the same float
    // operation order as world(). The selected endpoints bound even rounded
    // leaf coordinates by monotonicity, including cancellation at large offsets.
    const Vec3 lo{box.lo.x * scale.x, box.lo.y * scale.y, box.lo.z * scale.z};
    const Vec3 hi{box.hi.x * scale.x, box.hi.y * scale.y, box.hi.z * scale.z};
    const Vec3 a{std::min(lo.x, hi.x), std::min(lo.y, hi.y), std::min(lo.z, hi.z)};
    const Vec3 b{std::max(lo.x, hi.x), std::max(lo.y, hi.y), std::max(lo.z, hi.z)};
    float low[3], high[3];
    for (int i = 0; i < 3; ++i) {
        const float x = matrix[i], y = matrix[i + 3], z = matrix[i + 6];
        low[i] = (x < 0 ? b.x : a.x) * x + (y < 0 ? b.y : a.y) * y +
                 (z < 0 ? b.z : a.z) * z + matrix[i + 9];
        high[i] = (x < 0 ? a.x : b.x) * x + (y < 0 ? a.y : b.y) * y +
                  (z < 0 ? a.z : b.z) * z + matrix[i + 9];
    }
    return {{low[0], low[1], low[2]}, {high[0], high[1], high[2]}};
}

inline bool finite(const Vec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}
inline bool encloses(const Box& outer, const Box& inner) {
    return outer.lo.x <= inner.lo.x && outer.lo.y <= inner.lo.y && outer.lo.z <= inner.lo.z &&
           outer.hi.x >= inner.hi.x && outer.hi.y >= inner.hi.y && outer.hi.z >= inner.hi.z;
}
inline Box unite(const Box& a, const Box& b) {
    return {{std::min(a.lo.x, b.lo.x), std::min(a.lo.y, b.lo.y), std::min(a.lo.z, b.lo.z)},
            {std::max(a.hi.x, b.hi.x), std::max(a.hi.y, b.hi.y), std::max(a.hi.z, b.hi.z)}};
}
inline uint32_t rank_at(const uint8_t* ranks, uint32_t i) {
    const uint8_t* p = ranks + size_t(i) * 3;
    return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16;
}

struct LocalTriangle { Vec3 p[3]; CollisionSource source; };
struct Placement {
    uint32_t first_id, count, local_mesh;
    float matrix[12];
    Vec3 scale;
};
struct Cook {
    std::vector<std::vector<LocalTriangle>> meshes;
    std::vector<Placement> placements;
};

struct View {
    const Mesh* meshes = nullptr;
    const Vec3* vertices = nullptr;
    const Triangle* triangles = nullptr;
    const Node* nodes = nullptr;
    const Instance* instances = nullptr;
    const Node* tlas = nullptr;
    const uint32_t* order = nullptr;
    const uint8_t* rank = nullptr;
    uint32_t instance_count = 0;
};
} // namespace alc3
} // namespace amr
