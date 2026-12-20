#pragma once

#include "vita/scene_lod.h"
#include <chrono>
#include <utility>

namespace amr::vita {

// One live transition, with immutable staged files. Only the worker touches
// the pair until its owner joins. Never publish a partial scene or let the
// live sidecar checks substitute for qualification's full verification.
class ScenePrefetch {
public:
    static bool fits(uint64_t heap_free, uint64_t vsc, uint64_t vsl) {
        constexpr uint64_t mib = 1024 * 1024;
        // Allow for expanded tables, I/O buffers, audio rebinding and fragmentation.
        return vsc && vsl && vsc <= 32 * mib && vsl <= 24 * mib &&
               heap_free >= vsc + vsl + 48 * mib;
    }

    bool prepare(const std::string& path, std::string& error) {
        *this = {};
        SceneData scene;
        SceneLods lods;
        const auto start = Clock::now();
        if (!load_scene_file(path, &scene, &error)) return false;
        const auto loaded = Clock::now();
        if (!load_scene_lods(path + ".vsl", path, scene, &lods, &error, false)) return false;
        vsc_ms = Millis(loaded - start).count();
        vsl_ms = Millis(Clock::now() - loaded).count();
        path_ = path;
        scene_ = std::move(scene);
        lods_ = std::move(lods);
        return true;
    }

    bool take(const std::string& path, bool full_verify, SceneData& scene, SceneLods& lods) {
        if (full_verify || path_.empty() || path != path_) return false;
        path_.clear();
        scene = std::move(scene_);
        lods = std::move(lods_);
        return true;
    }

    double vsc_ms = 0, vsl_ms = 0;

private:
    using Clock = std::chrono::steady_clock;
    using Millis = std::chrono::duration<double, std::milli>;
    std::string path_;
    SceneData scene_;
    SceneLods lods_;
};

}  // namespace amr::vita
