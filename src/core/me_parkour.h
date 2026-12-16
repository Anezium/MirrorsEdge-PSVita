#pragma once

#include <cstdint>
#include <functional>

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

class MeParkourInput {
public:
    void update(uint32_t buttons, const std::function<void(const char*)>& send);
    bool tick(MeWorld& session, const PadSample& sample);

private:
    uint32_t held_ = 0;
};

void register_me_parkour_natives(World& world, Vm& vm);
}  // namespace amr
