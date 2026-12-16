#pragma once

#include <string>
#include <vector>

#include "vita/alice_file.h"

namespace amr {
class World;
namespace vita {

// The renderer owns all three output streams. Call skin only after retiring
// the previous frame; the same path runs against ordinary RAM on the host.
class MeCharacters {
public:
    bool load(World& world, const std::string& dir, std::string& error);
    bool skin(World& world, AliceDrawVertex* arms, AliceDrawVertex* legs, AliceDrawVertex* npc);

    AliceMesh upper;
    std::vector<AliceMesh> parts, npcs;
    std::vector<uint8_t> visible;

private:
    AliceAnim stand_;
    std::vector<BoneXform> pose_;
    std::vector<Mat4> palette_;
    std::vector<float> normals_;
    uint64_t revision_ = ~uint64_t(0);
    Object* celeste_ = nullptr;
    void bind_celeste(World& world);
};

}  // namespace vita
}  // namespace amr
