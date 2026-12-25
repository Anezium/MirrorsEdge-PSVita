#pragma once
// The order in which the console draws the scene.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>

#include "vita/camera.h"
#include "vita/decal.h"
#include "vita/scene_materials.h"

namespace amr::vita {

// keep_order.flag: a frame whose scene shows the same things keeps the list and the order of the frame before.
inline bool keep_order = false;

class SceneOrder {
public:
    struct Entry { uint64_t key; uint32_t index; };
    // Opaque and masked draws by state of the GPU, the others from far to near.
    std::vector<Entry> opaque, masked;
    std::vector<std::pair<float, size_t>> blended;
    uint64_t kept = 0;  // frames that kept the order

    struct Look {
        bool runner_vision = false, white = false, masked_apart = false, decals = false, movers = true;
        bool operator!=(const Look& o) const {
            return runner_vision != o.runner_vision || white != o.white || masked_apart != o.masked_apart ||
                   decals != o.decals || movers != o.movers;
        }
    };

    // visible(draw), srgb(slot), and lack(name) for the first draw that cannot look as cooked.
    // `brief`: read each material from a short table that is made again only when a material changes.
    template<class Visible, class Srgb, class Lack>
    void build(const std::vector<SceneDraw>& draws, const std::vector<float>& centers, const SceneTables& tables,
               const Look& look, const Camera& eye, SceneMaterialAudit& audit, Visible visible, Srgb srgb, Lack lack, bool brief = false) {
        opaque.clear();
        masked.clear();
        blended.clear();
        far_.clear();
        const auto before = audit;
        const auto state = [&](const SceneMaterial* material, int slot) {
            const uint32_t flags = material ? material->flags : 0;
            return (uint64_t((flags & kMaterialMasked) != 0) << 56) | (uint64_t((flags & kMaterialVertexLight) != 0) << 55) |
                   (uint64_t((flags & kMaterialTwoSided) != 0) << 54) |
                   (uint64_t(!look.white && slot >= 0 && srgb(slot)) << 53) |
                   (uint64_t(material && material->vision_amount(look.runner_vision) > 0) << 52) |
                   (uint64_t(flags >> 16) << 36) | (uint64_t(uint32_t(slot + 1) & 0xffffu) << 4);
        };
        const auto lit = [](uint64_t key, int light) { return key | (uint64_t(uint32_t(light + 1) & 0xffffu) << 20); };
        if (brief && (briefed_ != tables.material_revision() || brief_look_ != look)) {
            briefs_.resize(tables.materials().size());
            for (size_t m = 0; m < briefs_.size(); ++m) {
                SceneDraw one;
                one.material_index = int(m);
                const auto [material, slot, light] = tables.picture(one);
                const uint32_t flags = material ? material->flags : 0;
                const bool whole = material && (material->texture_index < 0 || slot >= 0) &&
                                   !(flags & (kMaterialTranslucent | kMaterialAdditive | kMaterialModulate));
                briefs_[m] = whole ? state(material, slot) : kReadMaterial;
            }
            briefed_ = tables.material_revision();
            brief_look_ = look;
        }
        for (size_t i = 0; i < draws.size(); ++i) {
            const SceneDraw& draw = draws[i];
            if (!visible(draw)) continue;
            if (brief && size_t(draw.material_index) < briefs_.size()) {  // -1 is beyond the end
                const uint64_t key = briefs_[size_t(draw.material_index)];
                if (key != kReadMaterial) {
                    ++audit.draws;
                    const int light = key & kVertexLight ? -1 : tables.light(draw);
                    (look.masked_apart && key & kMasked ? masked : opaque).push_back({lit(key, light), uint32_t(i)});
                    continue;
                }
            }
            const auto [material, slot, light] = tables.picture(draw);
            if (audit.draw(material, slot, draw.material_index)) lack(audit.first);
            const uint32_t flags = material ? material->flags : 0;
            if (flags & (kMaterialTranslucent | kMaterialAdditive | kMaterialModulate)) {
                // Straight alpha with depth writes off has no effect at zero.
                if ((flags & kMaterialConstantOpacity) && material->opacity() == 0.f) continue;
                far_.push_back({uint32_t(i), uint32_t((draw.flags & kSceneDecalOnGlass) ? glass_under(draws, i) : i),
                                (draw.flags & (kSceneDecal | kSceneDecalOnGlass)) == kSceneDecal});
                continue;
            }
            const uint64_t key = lit(state(material, slot), light);
            (look.masked_apart && key & kMasked ? masked : opaque).push_back({key, uint32_t(i)});
        }
        const auto less = [](const Entry& a, const Entry& b) { return a.key < b.key; };
        std::stable_sort(opaque.begin(), opaque.end(), less);
        std::stable_sort(masked.begin(), masked.end(), less);
        counted_ = {audit.draws - before.draws, audit.no_material - before.no_material, audit.no_texture - before.no_texture};
        look_ = look;
        revision_ = tables.revision();
        good_ = true;
        sort_blended(draws, centers, tables, eye);
    }

    // The same result as build(), when the draws show the same things as in the frame before (Resident::upload).
    bool keep(const std::vector<SceneDraw>& draws, const std::vector<float>& centers, const SceneTables& tables,
              const Look& look, const Camera& eye, SceneMaterialAudit& audit) {
        if (!good_ || revision_ != tables.revision() || !(look == look_)) return false;
        audit.draws += counted_[0];
        audit.no_material += counted_[1];
        audit.no_texture += counted_[2];
        blended.clear();
        sort_blended(draws, centers, tables, eye);
        ++kept;
        return true;
    }
    void forget() { good_ = false; }

private:
    void sort_blended(const std::vector<SceneDraw>& draws, const std::vector<float>& centers, const SceneTables& tables,
                      const Camera& eye) {
        for (const auto& f : far_) {
            const float* c = &centers[size_t(f.center) * 3];
            float moved[3];
            if (const int binding = draws[f.index].binding_index; look_.movers && binding >= 0) {
                const float* m = tables.movers()[size_t(binding)].delta;
                for (int r = 0; r < 3; ++r) moved[r] = m[r] * c[0] + m[4 + r] * c[1] + m[8 + r] * c[2] + m[12 + r];
                c = moved;
            }
            const float dx = c[0] - eye.x, dy = c[1] - eye.y, dz = c[2] - eye.z;
            blended.emplace_back(f.on_wall ? INFINITY : dx * dx + dy * dy + dz * dz, f.index);
        }
        std::sort(blended.begin(), blended.end(), [](const auto& a, const auto& b) {
            return a.first != b.first ? a.first > b.first : a.second < b.second;
        });
    }

    static constexpr uint64_t kMasked = 1ull << 56, kVertexLight = 1ull << 55, kReadMaterial = ~0ull;
    std::vector<uint64_t> briefs_;  // the key of each material without its light map
    uint64_t briefed_ = 0;
    Look brief_look_;

    struct Far { uint32_t index, center; bool on_wall; };
    std::vector<Far> far_;
    std::array<uint64_t, 3> counted_{};
    uint64_t revision_ = 0;
    Look look_;
    bool good_ = false;
};

// The parts of a draw that decide its place in the order. A level of detail changes only the others.
inline bool shows_the_same(const SceneDraw& a, const SceneDraw& b) {
    return a.material_index == b.material_index && a.lightmap_index == b.lightmap_index &&
           a.binding_index == b.binding_index && a.flags == b.flags;
}

}  // namespace amr::vita
