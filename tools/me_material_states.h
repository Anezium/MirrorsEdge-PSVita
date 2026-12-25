#pragma once
// Looks that a baked material can take in the game: a scalar parameter that Kismet sets, and the
// Runner Vision paint. One image holds one look, so the cook bakes the others next to it.

#include <map>
#include <set>

#include "me_diffuse_material.h"
#include "../src/vita/me_scene_material.h"

namespace amr::me {

// Values that the Kismet of the loaded maps gives to each instance, by lower-case parameter name.
using SettableScalars = std::map<Object*, std::map<std::string, std::set<float>>>;
inline SettableScalars settable_scalars(Linker& lk) {
    SettableScalars out;
    for (auto* op : lk.objects()) {
        if (!op || !op->cls || !op->props || !apt::is_a(op, "SeqAct_SetMatInstScalarParam")) continue;
        auto* instance = apt::property(op, "MatInst").object();
        const auto name = apt::property(op, "ParamName").as<Name>(PropKind::Name);
        const float value = apt::property(op, "ScalarValue").as<float>(PropKind::Float);
        if (instance && name != Name{} && std::isfinite(value))
            out[instance][NameTable::lower(names().str(name))].insert(value);
    }
    return out;
}

struct MaterialState {
    vita::MeMaterialLook look;
    graph::Program program;
};

// Every other look of a compiled material. `base` is its authored look without the paint. Empty
// when there is none, or when there are more than `most`.
inline std::vector<MaterialState> material_states(Object* obj, MaterialBlend blend, const graph::Program& base,
        const std::map<std::string, std::set<float>>* settable, bool runner, size_t most = 8, const graph::Settings& from = {}) {
    std::vector<vita::MeMaterialLook> looks{{}};
    for (const auto& [name, authored] : base.scalars) {
        if (!settable) break;
        const auto it = settable->find(name);
        if (it == settable->end()) continue;
        auto values = it->second;
        values.erase(authored);
        std::vector<vita::MeMaterialLook> next;
        for (auto look : looks) {
            look.scalars.push_back({name, authored, authored});
            next.push_back(look);
            for (float v : values) {
                look.scalars.back().value = v;
                next.push_back(look);
            }
        }
        looks = std::move(next);
    }
    // The paint of a plain surface is a tint at run time. A surface that glows adds it in its graph.
    if (runner && base.runner && (base.glow >= 0 || base.emission >= 0))
        for (size_t i = 0, n = looks.size(); i < n; ++i) {
            looks.push_back(looks[i]);
            looks.back().runner = true;
        }
    std::vector<MaterialState> out;
    if (looks.size() > most + 1) return out;
    for (size_t i = 1; i < looks.size(); ++i) {
        graph::Settings settings = from;
        for (const auto& s : looks[i].scalars) settings.scalars[s.name] = s.value;
        settings.runner = looks[i].runner ? 1.f : 0.f;
        settings.keep_dark = true;
        auto p = graph::Compiler(obj, settings).compile(blend);
        if (p.complete() && (p.glow >= 0) == (base.glow >= 0)) out.push_back({looks[i], std::move(p)});
    }
    return out;
}

}  // namespace amr::me
