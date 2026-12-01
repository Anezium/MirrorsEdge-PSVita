#pragma once

#include <functional>
#include "particle_program.h"

namespace amr::particles {

struct VisualPose {
    Vec3 origin{};
    Vec3 axes[3]{{1,0,0}, {0,1,0}, {0,0,1}};
    Vec3 scale{1,1,1};
};

enum class VisualAction : uint8_t { Activate, Deactivate, Kill, Remove, Parameters, Step };

struct VisualCommand {
    VisualAction action;
    uint32_t component = 0, generation = 0;
    std::shared_ptr<const Program> program; // Activate only, uncooked diagnostic fallback
    std::shared_ptr<const apt::Image> image; // Activate only, pinned across streaming unload
    uint32_t template_id = 0;
    std::vector<VisualParameter> parameters; // Parameters only
    VisualPose pose; // Step only
    float dt = 0, fov = 0, world_dilation = 1;
    int lod = 0;
    bool suppress = false, just_attached = false, player_owned = false;
};

struct ParticleVertex {
    Vec3 position;
    uint8_t rgba[4];
    uint8_t first, second, corner, blend; // corner in low 2 bits, RGB exponent above
    unsigned corner_index() const { return corner & 3u; }
    float rgb_scale() const { return float(1u << ((corner >> 2) & 15u)); }
};
static_assert(sizeof(ParticleVertex) == 20);

enum class VisualPriority : uint8_t { Ambient, Smoke, Effect, Death, Contact, Blade };

struct VisualBatch {
    const VisualMaterial* material = nullptr;
    uint32_t first = 0, count = 0; // quads
    uint16_t columns = 1, rows = 1;
    bool two_tap = false;
    VisualPriority priority = VisualPriority::Effect;
};

struct VisualView {
    VisualPose camera; // axes forward, right, up
    float tan_half_vertical = 1, aspect = 1;
    float near = 1, far = 20000;
    unsigned width = 960, height = 544;
};

struct VisualFrame {
    std::vector<ParticleVertex> vertices;
    std::vector<VisualBatch> batches;
    double pixels = 0;
};

VisualPriority visual_priority(const std::string& path, const std::string& emitter);

struct VisualStats {
    size_t live = 0, requested = 0, shed = 0;
};

class VisualSimulator {
public:
    static constexpr size_t budget = 1024;
    // The dispatcher runs both jobs and joins before returning. Component
    // siblings always run in the same job. Without a dispatcher both run serially.
    using Job = std::function<void()>;
    using Dispatch = std::function<void(const Job&, const Job&)>;
    VisualSimulator();
    ~VisualSimulator();
    void advance(const std::vector<VisualCommand>& commands, const Dispatch& dispatch = {});
    // Batch material pointers live until the next advance.
    void build(const VisualView& view, VisualFrame& frame) const;
    VisualStats stats() const;
    // Test/diagnostic access to a single live particle.
    struct Sample {
        Vec3 position{}, velocity{}, size{}, color{}, orbit{};
        float alpha = 1, age = 0, lifetime = 0, rotation = 0, rotation_rate = 0, blend = 0;
        uint8_t first = 0, second = 0;
        std::array<float, 4> dynamic{};
    };
    bool sample(uint32_t component, size_t slot, size_t particle, Sample* out) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Calibrated layers over the center of the combat view, in the same sprite
// stream and blend path as ordinary particles. No world actors are involved.
void build_particle_probe(const VisualView& view, unsigned quads, VisualFrame& frame);

} // namespace amr::particles
