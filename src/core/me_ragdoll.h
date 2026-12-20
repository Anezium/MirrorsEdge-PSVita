#pragma once

#include <vector>

#include "skelmesh.h"

namespace amr {
class World;

// Full physics handoff for a fallen TdBotPawn. This owns a copy of the
// PhysicsAsset shapes and joint frames. It holds no pointers into streamed
// packages. The pawn's script still owns collision, lifetime and recycling.
class MeRagdoll {
public:
    bool start(World& world, Object* component, const SkelMesh& mesh,
               const std::vector<BoneXform>& local);
    void advance(World& world, Object* component, const SkelMesh& mesh, float dt,
                 std::vector<BoneXform>& local);
    size_t body_count() const { return bodies_.size(); }
    size_t joint_count() const { return joints_.size(); }
    bool asleep() const { return asleep_; }

private:
    struct Shape {
        Vec3 center{}, x{}, y{}, z{};  // box half axes or capsule half segment Z
        float radius = 0;
    };
    struct Body {
        Quat rotation{}, previous_rotation{};
        Vec3 center{}, position{}, previous{}, velocity{}, angular{};
        float inverse_mass = 0, inverse_inertia = 0;
        float friction = 0, restitution = 0, linear_damping = 0, angular_damping = 0;
        float sleep_energy = 0;
        std::vector<Shape> shapes;
        Vec3 probe{}, normal{}, floor{};
        bool sampled = false;
        bool touching = false;
        bool read(Object* setup);
        void support(Object* pawn, Vec3 origin);
        void contact();
        void rotate(Vec3 vector);
    };
    struct Joint {
        int child, parent;
        Vec3 a{}, b{};
        Quat frame_a{}, frame_b{};
        Vec3 limits{};
        void project(Body& first, Body& second) const;
    };
    void step(Object* owner, float gravity, float dt);
    std::vector<Body> bodies_;
    std::vector<Joint> joints_;
    std::vector<int> by_bone_;
    std::vector<BoneXform> composed_;
    Vec3 origin_{};
    float pending_ = 0;
    float quiet_time_ = 0;
    bool active_ = false, initial_ = true, asleep_ = false;
};

}  // namespace amr
