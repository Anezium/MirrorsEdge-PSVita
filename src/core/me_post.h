#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>

namespace amr {
class Linker;
class Vm;
struct Object;

struct MePostSettings {
    static constexpr int segments = 15;
    float slope[segments + 1][3]{};
    float intercept[segments + 1][3]{};
    float low = 1, high = 1, speed_up = 0, speed_down = 0, manual = 1;
    float duration = 1, desaturation = 0;
    float highlights[3]{1,1,1}, midtones[3]{1,1,1}, shadows[3]{};

    bool valid() const;
    float bound(float x) const {
        // Subway_MoPu #7099 has low=1 and high=.7. PC MAX then MIN also
        // defines the result while the interpolated bounds cross.
        return std::min(high, std::max(low, x));
    }

    // FTdToneMappingPixelShader samples a 16-entry point table at x * 15/16.
    // The last entry represents the endpoint, not another interpolation pair.
    float evaluate(float x, int channel) const {
        x = std::isfinite(x) ? std::clamp(x, 0.f, 1.f) : 0.f;
        const int i = int(x * segments);
        return std::clamp(slope[i][channel] * x + intercept[i][channel], 0.f, 1.f);
    }
};

struct MePost : MePostSettings {
    // Borrowed from the owning session. World creation follows map loading.
    Vm* vm = nullptr;
};

struct MePostVolume {
    const MePostSettings* settings;
    float priority;
    bool enabled, inside;
};

// Per view. The actor list is refreshed only at registration changes.
// No spatial blend shell in v536. Entry/exit use the destination duration.
class MePostVolumeEvaluator {
public:
    void reset(const MePost& post);
    // Reads the live World, its name table and the volume shape cache. Call on
    // the simulation thread while no frame is in flight. The render owner may
    // overlap the next tick, so it must never call this.
    void select_camera(float x, float y, float z);
    // Uses only the state copied by select_camera. Safe on the render owner.
    void adapt(float dt, float luminance = .25f) { advance(target_, target_key_, dt, luminance); }
    void update_camera(float x, float y, float z, float dt, float luminance = .25f) {
        select_camera(x, y, z);
        adapt(dt, luminance);
    }
    void update(const MePostVolume* volumes, size_t count, float dt, float luminance = .25f);
    const MePostSettings& settings() const { return current_; }
    float exposure() const { return gain_; }
private:
    void advance(const MePostSettings& target, const void* key, float dt, float luminance);
    MePost world_;
    MePostSettings current_, target_;
    const void* target_key_ = nullptr; // identity only, never dereferenced
    const void* selected_ = nullptr;
    float elapsed_ = 0, gain_ = 1;
    uint64_t revision_ = ~uint64_t(0);
    uint32_t generation_ = 0;
    std::array<Object*, 32> actors_{}; // campaign peak 28 per chapter
    size_t count_ = 0;
};

bool read_me_post(Linker& linker, const std::string& level, MePost& out, std::string& error);
}  // namespace amr
