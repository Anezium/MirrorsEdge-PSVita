#pragma once
#include "objects.h"
#include <vector>

namespace amr {
// Hint the two dependent loads in a snapshot walk. Never carry a flag
// value across a callback, even when the actor list itself is unchanged.
inline void prefetch_actor(const std::vector<Object*>& actors, size_t i) {
#if defined(__GNUC__)
    if (i + 12 < actors.size()) __builtin_prefetch(actors[i + 12], 0, 1);
    if (i + 6 < actors.size()) {
        if (auto* next = actors[i + 6]) __builtin_prefetch(next->props, 0, 1);
    }
#endif
}
}
