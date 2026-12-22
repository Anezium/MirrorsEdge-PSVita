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
constexpr uint32_t kTerrainVersion = 4;
constexpr const char* kTerrainAlgorithm = "level-collision-3-terrain-1";
inline bool valid_version(unsigned format, uint32_t version) {
    return version == format || (format == 3 && version == kTerrainVersion);
}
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
// Full-resolution cooked component grid, split into small tiles for world
// broad phase. Two bits per cell (hole and diagonal), and either uint16
// height samples or exact float32 world positions when the fit differs.
constexpr uint16_t kTileCells = 8;
constexpr uint8_t kHole = 1, kFlip = 2;
struct TerrainTile {
    Box box;
    float matrix[12];
    uint32_t offset, group, first_id;
    uint16_t x, y, width, height; // cell count along each axis
    uint32_t world_positions;

    size_t samples() const { return size_t(width + 1) * (height + 1); }
    size_t sample_bytes() const { return samples() * (world_positions ? sizeof(Vec3) : sizeof(uint16_t)); }
    uint32_t cells() const { return uint32_t(width) * height; }
    size_t data_bytes() const { return sample_bytes() + (cells() + 3) / 4; }
    uint8_t flags(const uint8_t* data, uint32_t cell) const {
        return (data[sample_bytes() + cell / 4] >> (2 * (cell % 4))) & 3;
    }
    Vec3 project(uint32_t column, uint32_t row, uint16_t sample) const {
        return transform_collision_point<3>(matrix, {1, 1, 1},
            {float(x + column), float(y + row), float(int32_t(sample) - 32768) * (1.f / 128.f)});
    }
    Vec3 vertex(const uint8_t* data, uint32_t column, uint32_t row) const;
    void corners(const uint8_t* data, uint32_t cell, Vec3 out[4]) const;
};
static_assert(sizeof(TerrainTile) == 96, "ALC3 terrain disk ABI");
constexpr uint8_t kTerrainCorners[2][2][3] = {{{0, 1, 3}, {0, 3, 2}}, {{0, 1, 2}, {2, 1, 3}}};
inline uint8_t terrain_cell_flags(const uint8_t* info, uint32_t width,
                                  uint32_t x, uint32_t y, uint32_t max_tessellation) {
    const uint32_t patch = (y - y % max_tessellation) * width + x - x % max_tessellation;
    return (info[patch] & kHole) | (info[y * width + x] & kFlip);
}
struct TerrainInput {
    bool present = false;
    std::vector<TerrainTile> tiles;
    std::vector<uint8_t> data;
};

struct Cook {
    std::vector<std::vector<LocalTriangle>> meshes;
    std::vector<Placement> placements;
    TerrainInput terrain;
};

// All resident geometries share one table. The level slot is valid only
// within the current set of trace windows, like the projection pointers.
// Like the trace windows, only the simulation thread may access this cache.
struct SweepMemo {
    struct Key {
        Vec3 start, dir, extent;
        float min_z, best;
        uint32_t best_rank, instance, eligible, mode, level;
    };
    static_assert(sizeof(Key) == 16 * sizeof(uint32_t), "compare exact query bits without padding");
    struct Entry {
        Key key{};
        uint32_t rank = UINT32_MAX;
        float time, depth;
        Vec3 normal;
        int32_t triangle, ordinal;
        CollisionSource source;
    };
    std::array<Entry, 512> slots{};
};
static_assert(sizeof(SweepMemo) <= 56 * 1024, "one sweep table per collision world");

// Only static placements participate. Keep leaf order and use a seven-bit
// mask (ALC3 stores the triangle count in three bits). A dense mesh can
// fall back to its own tree without evicting any of its neighbours.
struct WindowClip {
    struct Leaf { Node node; uint8_t mask; };
    static constexpr size_t capacity = 512, per_mesh = 64;
    enum class State : uint8_t { Pending, Clipped, Traverse };
    struct Slot {
        uint16_t first = 0;
        uint8_t count = 0;
        State state = State::Pending;
    };
    Vec3 center{}, span{};
    std::vector<Leaf> leaves;
    std::vector<Slot> slots;
    void build(Slot& slot, const View& view, const Instance& in);
    static bool touches(Vec3 center, Vec3 span, Vec3 a, Vec3 b, Vec3 c);
};

// Scratch for short movement sweeps in a single LevelCollisionWorld.
// Only immutable cooked placements are keys. Dropping or replacing any
// resident geometry invalidates the entire table before reuse.
struct ProjectionCache {
    WindowClip* clip = nullptr;
    size_t first_instance = 0;
    uint32_t level = 0;
    std::unique_ptr<SweepMemo> sweeps;
    struct Bounds {
        const Instance* instance = nullptr;
        const Box* local = nullptr;
        Box world;
    };
    struct Face {
        const Instance* instance = nullptr;
        const Triangle* local = nullptr;
        Vec3 a, b, c, normal;
        bool reversed;
    };
    std::array<Bounds, 1024> bounds;
    std::array<Face, 512> faces;

    // Drop unused stride bits (128-byte instances, 2-byte aligned
    // triangles). A collision only evicts a slot, both keys are checked.
    static uint32_t hash(const Instance& in, const void* local) {
        return uint32_t(uintptr_t(&in) >> 7) * 0x9e3779b1u +
               uint32_t(uintptr_t(local) >> 1) * 0x85ebca6bu;
    }
    const Box& project(const Instance& in, const Box& box) {
        auto& slot = bounds[hash(in, &box) >> 22];
        if (slot.instance != &in || slot.local != &box)
            slot = {&in, &box, in.project(box)};
        return slot.world;
    }
    const Face& project(const Instance& in, const Triangle& tri, const Vec3* positions, bool reverse);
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
    uint32_t mesh_triangles = 0;
    const TerrainTile* tiles = nullptr;
    const uint8_t* terrain_data = nullptr;
    uint32_t tile_count = 0;
};
} // namespace alc3

class Package;
bool package_has_terrain(const Package&);
} // namespace amr
