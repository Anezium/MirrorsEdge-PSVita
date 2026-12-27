#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

namespace amr::vita {

struct SceneDrawOrder { uint64_t key; uint32_t index; int32_t mover; };
struct SceneBlendOrder { float distance; uint32_t index; int32_t mover; };

// Both views append in ascending draw index, then ascending wearer. Break
// state ties in that same order without stable_sort's temporary buffer.
inline void sort_world_draws(std::vector<SceneDrawOrder>& draws) {
    std::sort(draws.begin(), draws.end(), [](const SceneDrawOrder& a, const SceneDrawOrder& b) {
        if (a.key != b.key) return a.key < b.key;
        return a.index != b.index ? a.index < b.index : a.mover < b.mover;
    });
}

inline void sort_world_draws(std::vector<SceneBlendOrder>& draws) {
    std::sort(draws.begin(), draws.end(), [](const SceneBlendOrder& a, const SceneBlendOrder& b) {
        if (a.distance != b.distance) return a.distance > b.distance;
        return a.index != b.index ? a.index < b.index : a.mover < b.mover;
    });
}

} // namespace amr::vita
