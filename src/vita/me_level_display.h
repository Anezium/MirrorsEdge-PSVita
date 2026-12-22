#pragma once

#include "core/me_campaign.h"
#include "core/streaming.h"

namespace amr::vita {

// Flight can show only part of an authored set during Kismet exchanges.
// The route predicts reads only. It never grants visibility.
struct FlightDisplay {
    campaign::Levels visible, ahead, keys;
    int zone = -1;
    std::vector<uint8_t> previous;

    bool sample(const campaign::ChapterSpec& chapter, const StreamingState& state, int target) {
        const auto& levels = state.levels();
        bool changed = zone != target || previous.size() != levels.size();
        // The streaming table is append-only. A package spelling from
        // WorldInfo can differ in case from the installed file name.
        for (size_t i = keys.size(); i < levels.size(); ++i) {
            const auto* key = chapter.sublevel(levels[i].name);
            keys.push_back(key ? *key : levels[i].name);
        }
        previous.resize(levels.size());
        for (size_t i = 0; i < levels.size(); ++i) {
            const auto& l = levels[i];
            const uint8_t flags = l.loaded ? (l.visible ? 2 : 1) : 0;
            if (previous[i] != flags) changed = true;
            previous[i] = flags;
        }
        if (!changed) return false;
        zone = target;
        visible.assign(1, chapter.persistent);
        ahead.clear();
        for (size_t i = 0; i < levels.size(); ++i) {
            if (previous[i] == 2) visible.push_back(keys[i]);
            if (previous[i] == 1) ahead.push_back(keys[i]);
        }
        const unsigned next = zone == 0 ? 2 : (zone == 1 || zone == 4) ? 6 : unsigned(zone + 1);
        if (next < chapter.zones.size()) {
            const auto& preload = chapter.zones[next];
            ahead.insert(ahead.end(), preload.begin(), preload.end());
        }
        return true;
    }
};

} // namespace amr::vita
