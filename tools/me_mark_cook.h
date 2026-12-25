// The pictures of the marks that scripts put on the walls (bullets): one sheet for a chapter, and the cell of each material.
// core/me_decal_marks.h places them, docs/engine/rule-bullet-marks.md
#pragma once

#include <array>
#include <cmath>
#include <cstdio>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "core/linker.h"
#include "core/material.h"
#include "core/particle_source.h"
#include "me_decal_cook.h"

namespace amr::me {

constexpr int kMarkCell = 64;     // texels a side: a mark is 6 to 30 units wide
constexpr int kMarkLevels = 5;    // down to 4 texels a cell, so that no cell leaks into the next

struct MarkPicture {
    std::string path;
    std::vector<float> factor;  // kMarkCell squared, three numbers each
    float most = 0, least = 1;
};

// A decal of a level is placed by its designer and cooked with the walls. The others wait for a script.
inline bool script_decal(Object* o) {
    return o && o->cls && o->export_index >= 0 && apt::is_a(o, "DecalComponent") && !(o->outer && apt::is_a(o->outer, "DecalActor"));
}

template<class Load>
bool mark_picture(Linker& lk, Object* material, const Load& load, MarkPicture& out, std::string& why) {
    const auto info = resolve_material(lk, material);
    const auto* base = LevelDecals<int, int>::base_of(material);
    const auto model = apt::property(base, "LightingModel");
    if (info.blend != MaterialBlend::Modulate || !model.data || model.as<uint8_t>(PropKind::Byte) != 2) {
        why = std::string("it does not multiply the frame: ") + material_blend_name(info.blend);
        return false;
    }
    const auto program = graph::Compiler(material, graph::Settings{}).compile(info.blend);
    if (!program.complete() || program.color < 0 || program.emitter || (graph::streams(program, 4) & graph::view_input)) {
        why = program.error.empty() ? "its colour is no picture" : program.error;
        return false;
    }
    std::vector<float> linear;
    const auto baked = graph::bake(program, load, kMarkCell, nullptr, 0, 0, graph::scalar(1), false, true, 0, .5f, &linear);
    if (!baked.valid) {
        why = "the picture cannot be baked";
        return false;
    }
    out.path = material->path();
    out.factor.resize(size_t(kMarkCell) * kMarkCell * 3);
    const bool flat = baked.image.mips.empty();
    const int w = flat ? 1 : baked.image.mips[0].width, h = flat ? 1 : baked.image.mips[0].height;
    if (!flat && linear.size() < size_t(w) * h * 3) {
        why = "the picture has no numbers";
        return false;
    }
    // The mean of the texels under each cell texel, or the nearest one of a smaller picture.
    for (int y = 0; y < kMarkCell; ++y)
        for (int x = 0; x < kMarkCell; ++x)
            for (int k = 0; k < 3; ++k) {
                const int x0 = x * w / kMarkCell, x1 = std::max(x0 + 1, (x + 1) * w / kMarkCell);
                const int y0 = y * h / kMarkCell, y1 = std::max(y0 + 1, (y + 1) * h / kMarkCell);
                double sum = 0;
                for (int v = y0; v < y1; ++v)
                    for (int u = x0; u < x1; ++u) sum += flat ? baked.solid[k] : linear[(size_t(v) * w + u) * 3 + k];
                const float value = float(sum / ((x1 - x0) * (y1 - y0)));
                out.factor[(size_t(y) * kMarkCell + x) * 3 + k] = value;
                out.most = std::max(out.most, value);
                out.least = std::min(out.least, value);
            }
    return true;
}

// All pictures on one sheet, `across` cells a row.
inline TextureData mark_sheet(const std::vector<MarkPicture>& all, int across, bool* brightens) {
    TextureData sheet;
    const int side = across * kMarkCell;
    std::vector<float> linear(size_t(side) * side * 3, 1.f);
    *brightens = false;
    for (size_t i = 0; i < all.size(); ++i) {
        const int left = int(i) % across * kMarkCell, top = int(i) / across * kMarkCell;
        *brightens = *brightens || all[i].most > 1.001f;
        for (int y = 0; y < kMarkCell; ++y)
            std::copy_n(&all[i].factor[size_t(y) * kMarkCell * 3], kMarkCell * 3, &linear[(size_t(top + y) * side + left) * 3]);
    }
    sheet.name = "marks";
    sheet.width = sheet.height = side;
    for (int level = 0; level < kMarkLevels; ++level) {
        TextureMip mip;
        mip.width = mip.height = side >> level;
        sheet.mips.push_back(std::move(mip));
    }
    write_roots(sheet, std::move(linear), *brightens);
    return sheet;
}

}  // namespace amr::me
