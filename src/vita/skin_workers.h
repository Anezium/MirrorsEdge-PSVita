// Synchronous render-only skinning. Pose/world snapshots are owned by the
// caller until draw() joins; no worker can access the world or AnimTree.
#pragma once
#include <memory>
#include "vita/alice_file.h"

#ifndef AMR_SKIN_WORKERS
#define AMR_SKIN_WORKERS 3
#endif

namespace amr { namespace vita {
struct OutfitState {
    AliceMesh mesh;
    std::vector<int> attach;
    std::vector<AliceDrawVertex> vertices;
    std::vector<Mat4> palette;
    bool ok = false;
};
void outfit_attach(const AliceMesh& body, OutfitState* outfit);

class SkinWorkers {
public:
    // Total participants, including the calling thread; clamped to [1, 3].
    explicit SkinWorkers(unsigned participants = AMR_SKIN_WORKERS);
    ~SkinWorkers();
    SkinWorkers(const SkinWorkers&) = delete;
    SkinWorkers& operator=(const SkinWorkers&) = delete;
    unsigned participants() const;
    // A null tree mesh renders outfits only (the .van body stays on its old path).
    // Empty/wrong-sized pose draws outfits in bind pose, as before. Meshes and
    // attachment maps must remain immutable for this object's lifetime.
    void draw(const SkelMesh* tree_mesh, const std::vector<BoneXform>& pose,
              const AliceMesh& body, const Mat4& world, AliceDrawVertex* dst,
              size_t count, std::vector<OutfitState>* outfits);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} }
