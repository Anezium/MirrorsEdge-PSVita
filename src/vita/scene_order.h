#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

namespace amr::vita {

// The classifier visits draws by index, then the wearers of each body
// by increasing mover. Equal keys must keep exactly this order.
struct SceneDrawOrder {
    uint64_t key;
    uint32_t index;
    int32_t mover;
};

inline void sort_scene_draws(std::vector<SceneDrawOrder>& draws) {
    std::sort(draws.begin(), draws.end(), [](const auto& a, const auto& b) {
        if (a.key != b.key) return a.key < b.key;
        return a.index != b.index ? a.index < b.index : a.mover < b.mover;
    });
}

struct SceneBlendOrder {
    float distance;
    uint32_t index;
    int32_t mover;
};

inline void sort_blended_draws(std::vector<SceneBlendOrder>& draws) {
    std::sort(draws.begin(), draws.end(), [](const auto& a, const auto& b) {
        if (a.distance != b.distance) return a.distance > b.distance;
        return a.index != b.index ? a.index < b.index : a.mover < b.mover;
    });
}

} // namespace amr::vita
