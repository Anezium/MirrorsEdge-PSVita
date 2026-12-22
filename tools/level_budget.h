#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

#include "vita/level_resident.h"

namespace amr::vita::levels {

// Each list describes usable holes after persistent allocations. Preserve
// their order and never coalesce across a hole. All three are kernel banks,
// so a newlib allocation cannot contribute to any of them.
struct LevelBudget {
    std::array<std::vector<uint32_t>, 3> free;
    unsigned zone_blocks = 0;
    uint32_t video_limit = UINT32_MAX;
    bool phy_lights = true;
};

struct BudgetAllocator final : Allocator {
    explicit BudgetAllocator(const LevelBudget& profile) : remaining(profile.free) {}
    std::array<std::vector<uint32_t>, 3> remaining;
    uint32_t peak[3]{};

    bool take(Block& block) override {
        auto i = unsigned(block.memory);
        for (auto& hole : remaining[i]) {
            if (hole < block.reserved()) continue;
            block.id = int(&hole - remaining[i].data());
            hole -= block.reserved();
            peak[i] += block.reserved();
            return true;
        }
        return false;
    }

    void give(Block& block) override {
        remaining[unsigned(block.memory)][block.id] += block.reserved();
    }

    uint32_t largest(unsigned i) const {
        const auto& holes = remaining[i];
        return holes.empty() ? 0 : *std::max_element(holes.begin(), holes.end());
    }
};

inline bool admit(const Header& h, const LevelBudget& profile, BudgetAllocator& memory,
                  Pools& pools, Log log = nullptr) {
    if (profile.zone_blocks) return false;
    // At before_pools the reader, render and snapshot workers have not
    // started yet. Their stacks are outside the already reserved newlib heap.
    for (unsigned bytes : {128u*1024, 256u*1024, 256u*1024}) {
        auto& user = memory.remaining[2];
        auto it = std::find_if(user.begin(), user.end(), [&](auto n) { return n >= bytes; });
        if (it == user.end()) return false;
        *it -= bytes;
    }
    size_t video = 0;
    for (auto hole : memory.remaining[unsigned(Memory::Video)]) video += hole;
    return pools.init(h, level_video_limit(video, profile.video_limit), profile.phy_lights, log);
}

} // namespace amr::vita::levels
