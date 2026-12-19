#pragma once

#include <map>
#include <string>
#include <vector>

#include "anim.h"

namespace amr {
class World;

// SP00's placed SkeletalMeshActors use unblended AnimControl tracks. A
// route's displacement between rooftops lives on the root bone.
class MeMatineeActor {
public:
    bool prepare(World& world, Object* component, const std::vector<Object*>& tracks, std::string& error);
    void update(World& world);

    Object* component() const { return component_; }
    const SkelMesh& mesh() const { return mesh_; }
    const std::vector<BoneXform>& local_pose() const { return pose_; }
    const AnimSequence* sequence() const { return sequence_; }
    float time() const { return time_; }
    int bone_index(Name name) const;
    bool bone_transform(World& world, Name name, int space, BoneXform& out) const;

private:
    struct Key {
        const AnimSequence* sequence = nullptr;
        float start = 0, first = 0, last = 0, rate = 1;
        bool looping = false, reverse = false;
    };
    bool prepare_track(Object* track, std::string& error);
    Object* component_ = nullptr;
    SkelMesh mesh_;
    std::vector<Name> bone_names_;
    std::map<Object*, AnimSequence> sequences_;
    std::map<Object*, std::vector<Key>> tracks_;
    std::vector<BoneXform> pose_;
    const AnimSequence* sequence_ = nullptr;
    float time_ = 0;
};

// Keep the visible runner and the short cinematic's hidden attachment
// skeleton in the same coordinate system as the renderer and Kismet.
class MeMatineeCast {
public:
    bool prepare(World& world, std::string& error);
    void update(World& world);
    const MeMatineeActor* find(Object* component) const;
    const MeMatineeActor* celeste() const { return celeste_; }

private:
    std::map<Object*, MeMatineeActor> actors_;
    const MeMatineeActor* celeste_ = nullptr;
};
}  // namespace amr
