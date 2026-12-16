#pragma once

#include <cstdint>
#include <functional>
#include <unordered_map>

#include "anim.h"

namespace amr {
class MeWorld;
class Vm;
class World;
struct PadSample;

// ME-only mask; L2 and R2 are logical triggers, not physical Vita key codes.
enum MeButton : uint32_t {
    MeCross = 1 << 0, MeSquare = 1 << 1, MeCircle = 1 << 2, MeTriangle = 1 << 3,
    MeL1 = 1 << 4, MeR1 = 1 << 5, MeL2 = 1 << 6, MeR2 = 1 << 7, MeStart = 1 << 8
};

// Velocity for TdMove's precise flying (0) and arcing (2) vault legs.
Vec3 me_vault_velocity(Vec3 remaining, float speed, float vertical, float gravity,
                       float dt, bool arc);

class MeParkourInput {
public:
    MeParkourInput() = default;
    // Capture the two root tracks before MeWorld::prepare releases package bytes.
    explicit MeParkourInput(Linker& linker);
    void update(uint32_t buttons, const std::function<void(const char*)>& send);
    bool tick(MeWorld& session, const PadSample& sample);

private:
    void apply_root_turn(World& w, Object* pawn);
    struct Turn {
        AnimTrack root;
        float length;
    };
    std::unordered_map<Object*, Turn> turns_;
    Object* turn_node_ = nullptr;
    int last_yaw_ = 0;
    uint32_t held_ = 0;
};

void register_me_parkour_natives(World& world, Vm& vm);
}  // namespace amr
