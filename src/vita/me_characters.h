#pragma once

#include <memory>
#include <string>
#include <vector>

#include "vita/alice_file.h"
#include "vita/skin_workers.h"

namespace amr {
class World;
namespace vita {

// Capture the completed world tick on the game thread. The render owner
// consumes only the copied pose, never the tree or the actor pointers.
class MeCharacters {
public:
    bool load(World& world, const std::string& dir, std::string& error);
    bool capture(World& world);
    bool first_person_visible() const { return first_person_visible_; }
    bool skin(AliceDrawVertex* arms, AliceDrawVertex* legs, AliceDrawVertex* npc);

    AliceMesh upper;
    std::vector<AliceMesh> parts, npcs;
    std::vector<uint8_t> visible;

private:
    AliceAnim stand_;
    bool first_person_visible_ = false;
    bool npc_component_pose_ = false;
    std::vector<BoneXform> next_pose_;
    std::vector<BoneXform> pose_, npc_pose_, npc_composed_;
    Mat4 placement_, npc_placement_;
    float npc_time_ = 0;
    uint32_t npc_clip_ = 0, stage_clip_ = 0;
    std::vector<Mat4> palette_, npc_palette_;
    std::vector<float> normals_, npc_normals_;
    std::unique_ptr<SkinWorkers> workers_;
    // A distant pose can outlive a ring slot. Stage it once and copy the
    // owned fields into older slots. A near pose writes directly to GXM.
    struct NpcSlot { AliceDrawVertex* dst = nullptr; uint64_t serial = 0, use = 0; };
    std::vector<AliceDrawVertex> npc_stage_;
    bool stage_direct_ = false;
    Mat4 stage_placement_;
    float stage_time_ = 0;
    uint64_t stage_serial_ = 0, use_clock_ = 0;
    NpcSlot npc_slots_[2];
    uint64_t revision_ = ~uint64_t(0);
    Object* celeste_ = nullptr;
    void bind_celeste(World& world);
};

}  // namespace vita
}  // namespace amr
