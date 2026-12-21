#pragma once

#include <algorithm>
#include <cmath>
#include <cstring>

#include "core/gxm_swizzle.h"
#include "core/linker.h"
#include "core/material.h"
#include "core/me_runner_vision.h"
#include "core/texture.h"
#include "vita/scene_file.h"

namespace amr::vita {

// Tutorial_LW and Edge_Pt1_Spt use the same unlit mesh section. Both
// TextureSamples read T_AirlinerTrail_A. Neither supplies diffuse colour.
// Evaluate the two opacity pins into a linear U8_R111 view (white, alpha)
// so the existing straight-alpha pass can draw both moving actors.
class MeAirlinerTrail {
public:
    static constexpr unsigned width = 64, height = 256;
    static bool matches(const SceneMaterial& m) {
        return m.flags == kMaterialTranslucent &&
               m.name == "VH_BackdropVehicles.Airliner_01.M_AirlinerTrail";
    }

    // Both VTP and loose VTX1 uploads contain swizzled BC1 blocks. Read
    // them once, leaving the shared source and other descriptors untouched.
    bool prepare(const uint8_t* src, size_t size, int levels, bool srgb) {
        if (!src || levels < 1 || levels > 9) return false;
        uint8_t linear[256];
        for (int i = 0; i < 256; ++i)
            linear[i] = srgb ? uint8_t(std::lround(255 * std::pow(i / 255., 2.2))) : uint8_t(i);
        mips_.clear();
        bytes_ = 0;
        for (int l = 0; l < levels; ++l) {
            const unsigned w = std::max(1u, width >> l), h = height >> l;
            const unsigned bw = (w + 3) / 4, bh = (h + 3) / 4;
            const unsigned length = bw * bh * 8;
            if (size < length) return false;
            TextureMip mip;
            mip.width = int(w);
            mip.height = int(h);
            mip.data.resize(length);
            for (unsigned i = 0; i < bw * bh; ++i) {
                uint32_t x, y;
                if (!gxm_swizzle_element(i, bw, bh, &x, &y)) return false;
                std::memcpy(mip.data.data() + (y * bw + x) * 8, src + i * 8, 8);
            }
            std::vector<uint8_t> rgba;
            std::string error;
            if (!decode_texture_mip(mip, TextureFormat::DXT1, &rgba, &error)) return false;
            auto& out = mips_.emplace_back();
            out.w = w;
            out.h = h;
            out.red.resize(w * h);
            out.green.resize(w * h);
            for (unsigned i = 0; i < w * h; ++i) {
                out.red[i] = linear[rgba[i * 4]];
                out.green[i] = linear[rgba[i * 4 + 1]];
            }
            bytes_ += out.pitch() * h;
            if (l + 1 < levels) {
                const unsigned stride = (length + 15u) & ~15u;
                if (size < stride) return false;
                src += stride;
                size -= stride;
            }
        }
        return true;
    }

    size_t bytes() const { return bytes_; }

    // Panner SpeedY = 0.1. Interpolate the wrapped R rows in linear
    // space before multiplying by stationary G. No per-frame allocations.
    void update(uint8_t* dst, uint64_t time_us) const {
        const auto phase = unsigned(time_us % 10000000);
        for (const auto& m : mips_) {
            const unsigned offset = unsigned(uint64_t(phase) * m.h * 256 / 10000000);
            const unsigned f = offset & 255;
            for (unsigned y = 0; y < m.h; ++y) {
                const unsigned row = y + (offset >> 8);
                const auto* a = m.red.data() + (row & (m.h - 1)) * m.w;
                const auto* b = m.red.data() + ((row + 1) & (m.h - 1)) * m.w;
                const auto* g = m.green.data() + y * m.w;
                for (unsigned x = 0; x < m.w; ++x) {
                    const unsigned red = a[x] * (256 - f) + b[x] * f;
                    dst[x] = uint8_t((red * g[x] + 255 * 128) / (255 * 256));
                }
                dst += m.pitch();
            }
        }
    }

private:
    struct Masks {
        unsigned w, h;
        unsigned pitch() const { return std::max(8u, w); }  // GXM linear row alignment
        std::vector<uint8_t> red, green;
    };
    std::vector<Masks> mips_;
    size_t bytes_ = 0;
};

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
