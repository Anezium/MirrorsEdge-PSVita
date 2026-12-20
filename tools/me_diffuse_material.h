#pragma once

#include <algorithm>
#include <array>
#include <cmath>

#include "core/material.h"
#include "me_material_parameters.h"
#include "vita/scene_file.h"

namespace amr::me {

namespace diffuse {

// Resolve the selected path of an instance, closest override first. Native
// permutation tables are needed only if a switch is actually encountered.
struct Inputs {
    Object* base;
    std::vector<Object*> instances;
    std::vector<std::vector<uint8_t>> tables;

    explicit Inputs(Object* material) : base(material) {
        while (instances.size() < 16 && apt::is_a(base, "MaterialInstance")) {
            instances.push_back(base);
            base = apt::property(base, "Parent").object();
        }
    }

    apt::Value value(Object* e, const char* list, const char* fallback) const {
        const auto key = apt::property(e, "ParameterName").as<Name>(PropKind::Name);
        if (key != Name{}) {
            for (auto* obj : instances) {
                const auto v = params::parameter(obj, list, key);
                if (v.data) return v;
            }
        }
        return apt::property(e, fallback);
    }

    bool enabled(Object* e) {
        if (tables.empty() && !instances.empty()) {
            tables.resize(instances.size());
            for (size_t i = 0; i < instances.size(); ++i) {
                auto* obj = instances[i];
                if (!apt::property(obj, "bHasStaticPermutationResource").flag()) continue;
                if (!obj->package || obj->export_index < 0 ||
                    !obj->package->read_native_export(obj->export_index, tables[i]))
                    throw std::runtime_error(obj->path() + ": missing switch table");
            }
        }
        const Name key = apt::property(e, "ParameterName").as<Name>(PropKind::Name);
        for (size_t i = 0; i < instances.size(); ++i) {
            const int v = params::static_value(instances[i], tables[i], e, key, false);
            if (v >= 0) return v;
        }
        return apt::property(e, "DefaultValue").flag();
    }

    static Object* pin(Object* node, const char* port) {
        return apt::property(node, port).field("Expression").object();
    }

    Object* selected(Object* n) {
        for (int d = 0; n && d < 16; ++d) {
            if (apt::is_a(n, "MaterialExpressionStaticSwitchParameter"))
                n = pin(n, enabled(n) ? "A" : "B");
            else if (apt::is_a(n, "MaterialExpressionLinearInterpolate") && pin(n, "A") == pin(n, "B"))
                n = pin(n, "A");
            else return n;
        }
        return nullptr;
    }

    bool color(Object* e, std::array<float, 3>& rgb) const {
        if (apt::is_a(e, "MaterialExpressionConstant3Vector")) {
            int i = 0;
            for (auto* key : {"R", "G", "B"})
                rgb[i++] = apt::property(e, key).as<float>(PropKind::Float);
        } else if (apt::is_a(e, "MaterialExpressionVectorParameter")) {
            rgb = value(e, "VectorParameterValues", "DefaultValue")
                      .as<std::array<float, 3>>(PropKind::Struct, {-1.f,-1.f,-1.f});
        } else if (apt::is_a(e, "MaterialExpressionConstant")) {
            rgb.fill(apt::property(e, "R").as<float>(PropKind::Float));
        } else return false;
        return std::all_of(rgb.begin(), rgb.end(), [](float x) { return x >= 0 && std::isfinite(x); });
    }
};

}  // namespace diffuse

// Bake the linear diffuse multiplier into the existing fragment tint.
// The moving cubemap and macro dirt remain separate from this base term.
inline void apply_diffuse_tint(vita::SceneMaterial& m, const MaterialInfo& info) {
    using diffuse::Inputs;
    using apt::is_a;
    if (info.blend != MaterialBlend::Opaque || info.has_loi_strength ||
        (m.flags & vita::kMaterialRunnerVision) || m.diffuse_gain() != 1.f) return;
    Inputs in(info.material);
    if (!in.base || !in.base->package || !in.base->package->summary().is_me()) return;
    auto* n = in.selected(Inputs::pin(in.base, "DiffuseColor"));
    if (!n) return;
    auto* a = Inputs::pin(n, "A");
    auto* b = Inputs::pin(n, "B");
    std::array<float, 3> color{};
    if (m.texture_index < 0) {
        if (info.texture) return;
        // A reflective wall may still have a perfectly defined solid base.
        if (is_a(n, "MaterialExpressionAdd") && is_a(a, "MaterialExpressionMultiply") &&
            is_a(Inputs::pin(a, "A"), "MaterialExpressionTextureSampleParameterCube") &&
            is_a(Inputs::pin(a, "B"), "MaterialExpressionVectorParameter"))
            n = in.selected(b);
        if (!in.color(n, color)) return;
    } else {
        if (!info.texture || !is_a(n, "MaterialExpressionMultiply")) return;
        if (is_a(b, "MaterialExpressionPower") &&
            is_a(Inputs::pin(b, "Base"), "MaterialExpressionStaticComponentMaskParameter")) {
            n = in.selected(a);
            if (!is_a(n, "MaterialExpressionMultiply")) return;
            a = Inputs::pin(n, "A");
            b = Inputs::pin(n, "B");
        }
        a = in.selected(a);
        b = in.selected(b);
        if (is_a(a, "MaterialExpressionTextureSample")) std::swap(a, b);
        if (!is_a(b, "MaterialExpressionTextureSample") ||
            in.value(b, "TextureParameterValues", "Texture").object() != info.texture ||
            !in.color(a, color)) return;
        if (color == std::array<float, 3>{1,1,1}) return;
    }
    m.flags |= vita::SceneMaterial::kBaseTint;
    std::copy(color.begin(), color.end(), m.loi_color);
}

}  // namespace amr::me
