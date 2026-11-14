// Level collision geometry and queries.
//
// The collision world is built from the cooked packages of the loaded levels:
//   - the BSP of each level's UModel (nodes + vertex pool + points),
//   - the UPolys of every BlockingVolume's brush model,
//   - the kDOP triangle tree and LOD0 positions of every placed StaticMesh,
//   - the convex/box/sphere primitives of the StaticMesh BodySetup.
//
// Everything is flattened to world-space triangles (Unreal units, Z up) and
// indexed by a BVH. The query interface follows UE3's LineCheck: a segment with
// an axis-aligned extent (zero extent is a ray) and a point/box overlap test.
//
// The module reads export bytes only through Package::export_reader(); bodies
// must be resident, so load the level packages with Package::Mode::kWhole.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "objects.h"
#include "vm.h"  // Vec3

namespace amr {

class Linker;

enum class CollisionSource : uint8_t {
    None = 0,
    Bsp,         // level UModel
    Brush,       // BlockingVolume UPolys
    StaticMesh,  // kDOP collision triangles
    Convex,      // StaticMesh BodySetup convex hull
    Box,         // StaticMesh BodySetup box
    Sphere,      // StaticMesh BodySetup sphere
    Synthetic,   // add_triangle()/add_box()
};

const char* collision_source_name(CollisionSource s);

struct CollisionHit {
    bool hit = false;
    // Fraction of start -> end (0..1) at which the swept box centre touches.
    float time = 0.0f;
    // World position of the swept box centre at the hit (the contact point of
    // the box, not of its centre, is location - extent * normal).
    Vec3 location{0, 0, 0};
    // World unit normal of the triangle that limited the move, pointing away
    // from the surface.
    Vec3 normal{0, 0, 0};
    // Owner objects when the geometry came from one (null for synthetic data
    // and for exports the linker did not resolve).
    Object* actor = nullptr;
    Object* component = nullptr;
    CollisionSource source = CollisionSource::None;
    int32_t triangle = -1;  // index in the built triangle list, for debugging
};

struct CollisionStats {
    size_t levels = 0;
    size_t bsp_models = 0;
    size_t bsp_triangles = 0;
    size_t brush_models = 0;
    size_t brush_triangles = 0;
    size_t mesh_instances = 0;
    size_t mesh_triangles = 0;
    size_t convex_hulls = 0;
    size_t convex_triangles = 0;
    size_t boxes = 0;
    size_t box_triangles = 0;
    size_t spheres = 0;
    size_t sphere_triangles = 0;
    size_t sphyls = 0;
    size_t missing_meshes = 0;   // placed components whose mesh was not resident
    size_t bad_exports = 0;      // bodies the parsers could not walk
    size_t triangles = 0;        // total stored triangles
    size_t bvh_nodes = 0;
    size_t bytes = 0;            // triangle + BVH + order storage
};

class CollisionGeometry {
public:
    CollisionGeometry();
    ~CollisionGeometry();
    CollisionGeometry(const CollisionGeometry&) = delete;
    CollisionGeometry& operator=(const CollisionGeometry&) = delete;

    // Builds the collision world for the named level packages. The linker must
    // have linked the packages and instantiate_all() must have run so level
    // actors and their properties exist. Level packages must be loaded with
    // Package::Mode::kWhole so the cooked native tails (BSP, kDOP, UPolys) are
    // available. Returns false and fills *error only when no level is usable;
    // individual exports that fail to parse are counted in stats().bad_exports.
    bool build(Linker& lk, const std::vector<std::string>& level_packages, std::string* error);

    const CollisionStats& stats() const { return stats_; }
    const std::vector<std::string>& notes() const { return notes_; }

    // UE3-style line check. `extent` is the half-size of an axis-aligned box:
    // zero is a ray, non-zero sweeps that box from start to end. `time` in the
    // result is the fraction of the segment. Components whose
    // BlockZeroExtent/BlockNonZeroExtent flag excludes the query are skipped.
    // `only_component` limits the hit to that component's triangles (the
    // Actor.TraceComponent filter); null traces every component.
    // `min_normal_z` skips triangles whose unit normal Z is below it, which is
    // the floor query's walkable-surface filter (no wall can steal a t=0 hit).
    // `cull_backfaces` skips triangles whose normal points along the segment
    // (a surface the sweep moves away from); the pawn sweeps use it so a
    // t=0 touch of a surface behind the move cannot pin the box.
    CollisionHit line_trace(const Vec3& start, const Vec3& end,
                            const Vec3& extent = Vec3{0, 0, 0},
                            const Object* only_component = nullptr,
                            float min_normal_z = -2.0f,
                            bool cull_backfaces = false) const;

    // True when an axis-aligned box centred at `location` with half-size
    // `extent` overlaps a triangle that blocks that query. When `out` is
    // non-null it receives the overlapping triangle (time is 0).
    bool point_check(const Vec3& location, const Vec3& extent,
                     CollisionHit* out = nullptr) const;

    // Synthetic geometry for tests and tools. finalize() must be called after
    // the last add_* and before a query; build() calls it itself.
    void clear();
    void add_triangle(const Vec3& a, const Vec3& b, const Vec3& c, Object* actor = nullptr,
                      Object* component = nullptr, CollisionSource source = CollisionSource::Synthetic,
                      bool blocks_ray = true, bool blocks_box = true);
    // Axis-aligned box, 12 triangles.
    void add_box(const Vec3& center, const Vec3& half_extents, Object* actor = nullptr,
                 Object* component = nullptr, CollisionSource source = CollisionSource::Synthetic,
                 bool blocks_ray = true, bool blocks_box = true);
    void finalize();

    // Writes every triangle to a Wavefront OBJ (world units, Z up). `path` is
    // opened with fopen; returns false on a write error.
    bool write_obj(const std::string& path) const;

    // Total triangle count (finalize() is implied by build()).
    size_t triangle_count() const { return triangles_.size(); }

    // World-space bounds of every stored triangle (empty when there are none).
    Vec3 bounds_min() const { return bmin_; }
    Vec3 bounds_max() const { return bmax_; }
    bool contains(const Vec3& p, float margin) const;

private:
    struct Triangle {
        Vec3 a, b, c;
        Vec3 normal;
        Vec3 bmin, bmax;
        Object* actor = nullptr;
        Object* component = nullptr;
        uint8_t source = 0;   // CollisionSource
        uint8_t blocks = 0;   // 1 = zero extent (ray), 2 = non-zero extent (box)
    };
    struct BvhNode {
        Vec3 bmin, bmax;
        uint32_t left = 0, right = 0;  // internal node children
        uint32_t start = 0, count = 0; // leaf range in order_
    };

    void add_transformed(const Vec3& a, const Vec3& b, const Vec3& c, const float* m,
                         const Vec3& scale, Object* actor, Object* component,
                         CollisionSource source, bool blocks_ray, bool blocks_box);
    void build_bvh();
    uint32_t build_node(uint32_t start, uint32_t count);
    bool trace_node(uint32_t node, const Vec3& start, const Vec3& dir, const Vec3& extent,
                    float max_time, float* best, CollisionHit* hit,
                    const Object* only_component, float min_normal_z,
                    bool cull_backfaces) const;
    bool point_node(uint32_t node, const Vec3& center, const Vec3& extent, CollisionHit* out) const;

    std::vector<Triangle> triangles_;
    Vec3 bmin_{0, 0, 0};
    Vec3 bmax_{0, 0, 0};
    std::vector<uint32_t> order_;
    std::vector<BvhNode> nodes_;
    CollisionStats stats_;
    std::vector<std::string> notes_;
};

// Helpers shared by the host tool and tests: the UE3 rotator -> basis matrix
// used for actor transforms (pitch, yaw, roll in 65536 units per turn).
void collision_rot_axes(int32_t pitch, int32_t yaw, int32_t roll, float x[3], float y[3],
                        float z[3]);

// Actor transform used for placed components (DrawScale * DrawScale3D *
// rotation, translation in matrix[12..14]). `scale` receives the DrawScale
// product; both are identity when the actor is null. Returns false only for a
// null actor, in which case the outputs are identity.
bool collision_actor_transform(Object* actor, float matrix[16], float scale[3]);

// Cooked FMatrix array of a StaticMeshCollectionActor: one row-major 4x4 per
// component, translation in M[12..14], after the tagged body. Appends 16
// floats per matrix to `matrices` and returns the matrix count (0 when the
// export has no cooked tail or no components). Level packages must be whole.
size_t collision_collection_matrices(Object* collection_actor, std::vector<float>* matrices);

}  // namespace amr
