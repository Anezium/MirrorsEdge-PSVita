// Which level of a skeletal mesh the PC game draws at a distance. The rule and
// its evidence: docs/engine/perf-pc-mesh-levels.md.
#pragma once

#include <vector>

#include "core/pose_plan.h"
#include "vita/npc_cull.h"

namespace amr { namespace vita {

// The view that a level is chosen for. The PC game takes the picture's own size.
struct LevelView {
    Vec3 eye, forward;
    float screen = 0;  // half the picture in pixels over the tangent of half the view angle
    static LevelView from(const Camera& camera, float height);
};

// Size of a sphere in that view, in the unit of DisplayFactor.
float me_level_size(const NpcSphere& bounds, const LevelView& view);

// `rules` are those of level 1 and up. `drawn` is the level of the last picture:
// a level lighter than it must also pass the hysteresis.
int me_choose_level(float size, int drawn, const AliceLevelRule* rules, int count);

// Bounds of a component that has a physics asset: the box around its bodies in
// the current pose, not the sphere of the mesh.
class MePhysicsBounds {
public:
    const Object* asset() const { return asset_; }
    // Boxes, capsules, spheres, and the box of each convex hull. A body whose
    // bone the mesh lacks is left out.
    void read(Object* asset, const AliceMesh& mesh);
    // `pose` holds mesh-space transforms. False without a body.
    bool bounds(const std::vector<BoneXform>& pose, const Mat4& placement, NpcSphere* out) const;
    // The bones that bounds() and me_mesh_bounds() read.
    BoneSet bones() const {
        BoneSet all;
        all.set(0);
        for (const auto& shape : shapes_) all.set(size_t(shape.bone));
        return all;
    }

private:
    struct Shape {
        int bone;
        Vec3 center, half[3];
        float radius;
    };
    const Object* asset_ = nullptr;
    std::vector<Shape> shapes_;
};

// Bounds of a component without one: the authored sphere of the mesh, moved with its root bone.
NpcSphere me_mesh_bounds(const AliceMesh& mesh, const std::vector<BoneXform>& pose, const Mat4& placement);

} }  // namespace amr::vita
