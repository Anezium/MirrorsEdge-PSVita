#pragma once

#include <cmath>

#include "core/linker.h"
#include "core/material.h"
#include "core/me_runner_vision.h"
#include "vita/scene_file.h"

namespace amr::vita {

// Keep the diffuse slot (including the white fallback) independent of the
// authored opacity. The existing straight-alpha shader accepts it in uTint.a.
inline void apply_me_opacity(SceneMaterial& m, Object* source) {
    if (!(m.flags & kMaterialTranslucent) || (m.flags & kMaterialConstantOpacity)) return;
    if (const auto alpha = me_constant_opacity(source))
        m.flags |= kMaterialConstantOpacity | (uint32_t(*alpha * 255.f + .5f) << 8);
}

inline void apply_me_runner_lighting(SceneMaterial& m, const MaterialInfo& info) {
    const auto light = me_runner_lighting(info);
    auto hundredths = [](float x) -> uint32_t {
        if (!(x > 0.f && x <= 2.55f)) return 0;
        const uint32_t encoded = uint32_t(x * 100.f + .5f);
        return std::abs(float(encoded) / 100.f - x) < .00001f ? encoded : 0;
    };
    if (light.gain != 1.f) m.flags |= hundredths(light.gain) << 16;
    if (m.flags & kMaterialRunnerVision) m.flags |= hundredths(light.emission) << 24;
}

// Older VSC1 packs have the material path but no literal. The live PC graph
// retains the reflected pins after the package streams have been released.
inline void restore_me_opacity(SceneData& scene, Linker& linker) {
    for (auto& m : scene.materials)
        if ((m.flags & kMaterialTranslucent) && !(m.flags & kMaterialConstantOpacity))
            apply_me_opacity(m, linker.find(m.name));
}

// Material indices survive batching and LOD selection when the scene
// uses distinct materials. A stream transition invalidates only the
// gameplay indices. Nothing on the rendering thread dereferences actors.
class MeRunnerMaterials {
public:
    explicit MeRunnerMaterials(const SceneData& scene) {
        for (size_t i = 0; i < scene.materials.size(); ++i) {
            const auto& m = scene.materials[i];
            if (!m.runner_actor.empty()) bindings_.push_back({m.runner_actor, i, -1});
        }
    }

    template<class Publish>
    void capture(const MeRunnerVision& vision, Publish publish) {
        if (revision_ != vision.revision()) {
            for (auto& b : bindings_) b.slot = vision.find(b.actor);
            revision_ = vision.revision();
        }
        for (const auto& b : bindings_) publish(b.material, vision.strength(b.slot));
    }

private:
    struct Binding { std::string actor; size_t material; int slot; };
    std::vector<Binding> bindings_;
    uint64_t revision_ = 0;
};

}  // namespace amr::vita
