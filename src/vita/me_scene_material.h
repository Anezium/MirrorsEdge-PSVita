#pragma once

#include "core/linker.h"
#include "core/material.h"
#include "vita/scene_file.h"

namespace amr::vita {

// Keep the diffuse slot (including the white fallback) independent of the
// authored opacity. The existing straight-alpha shader accepts it in uTint.a.
inline void apply_me_opacity(SceneMaterial& m, Object* source) {
    if (!(m.flags & kMaterialTranslucent) || (m.flags & kMaterialConstantOpacity)) return;
    if (const auto alpha = me_constant_opacity(source))
        m.flags |= kMaterialConstantOpacity | (uint32_t(*alpha * 255.f + .5f) << 8);
}

// Older VSC1 packs have the material path but no literal. The live PC graph
// retains the reflected pins after the package streams have been released.
inline void restore_me_opacity(SceneData& scene, Linker& linker) {
    for (auto& m : scene.materials)
        if ((m.flags & kMaterialTranslucent) && !(m.flags & kMaterialConstantOpacity))
            apply_me_opacity(m, linker.find(m.name));
}

}  // namespace amr::vita
