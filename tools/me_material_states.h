#pragma once
// Looks that a baked material can take in the game: a scalar parameter that Kismet sets, and the
// Runner Vision paint. One image holds one look, so the cook bakes the others next to it.

#include <map>
#include <set>

#include "me_diffuse_material.h"
#include "../src/vita/me_scene_material.h"

namespace amr::me {

// Values that the Kismet of the loaded maps gives to each instance, by lower-case parameter name.
struct Settable {
    std::set<float> values;
    bool moves = false;  // a variable gives the value: anything between those of the maps
};
using SettableScalars = std::map<Object*, std::map<std::string, Settable>>;

// The variables that are linked to a property of an operation. An external one stands for those that the
// operation around its sequence links under its name.
inline std::vector<Object*> linked_variables(Object* op, const char* property, Name external = {}, int depth = 0) {
    std::vector<Object*> out;
    const auto links = apt::property(op, "VariableLinks");
    for (int i = 0; i < links.array().num && depth < 8; ++i) {
        const auto link = links.element(i);
        const auto name = link.field(external == Name{} ? "PropertyName" : "LinkVar").as<Name>(PropKind::Name);
        if (external == Name{} ? !(name == names().make(property)) : !(name == external)) continue;
        const auto variables = link.field("LinkedVariables");
        for (int j = 0; j < variables.array().num; ++j) {
            auto* var = variables.element(j).object();
            if (!var || !var->cls || !var->props) continue;
            if (!apt::is_a(var, "SeqVar_External")) { out.push_back(var); continue; }
            auto* around = apt::property(var, "ParentSequence").object();
            if (!around || !around->props) continue;
            for (auto* v : linked_variables(around, property, var->name, depth + 1)) out.push_back(v);
        }
    }
    return out;
}

inline SettableScalars settable_scalars(Linker& lk) {
    SettableScalars out;
    for (auto* op : lk.objects()) {
        if (!op || !op->cls || !op->props || !apt::is_a(op, "SeqAct_SetMatInstScalarParam")) continue;
        std::vector<Object*> instances;
        for (auto* var : linked_variables(op, "MatInst"))
            if (auto* o = apt::is_a(var, "SeqVar_Object") ? apt::property(var, "ObjValue").object() : nullptr) instances.push_back(o);
        if (instances.empty()) instances.push_back(apt::property(op, "MatInst").object());
        const auto name = apt::property(op, "ParamName").as<Name>(PropKind::Name);
        const float value = apt::property(op, "ScalarValue").as<float>(PropKind::Float);
        if (name == Name{} || !std::isfinite(value)) continue;
        const bool moves = !linked_variables(op, "ScalarValue").empty();
        for (auto* instance : instances) {
            if (!instance) continue;
            auto& known = out[instance][NameTable::lower(names().str(name))];
            known.values.insert(value);
            known.moves |= moves;
        }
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
        const std::map<std::string, Settable>* settable, bool runner, size_t most = 8, const graph::Settings& from = {}) {
    std::vector<vita::MeMaterialLook> looks;
    const bool paint = runner && base.runner && (base.glow >= 0 || base.emission >= 0);
    const auto combine = [&](bool steps) {
        looks.assign(1, {});
        for (const auto& [name, authored] : base.scalars) {
            if (!settable) break;
            const auto it = settable->find(name);
            if (it == settable->end()) continue;
            auto values = it->second.values;
            values.insert(authored);
            const float low = *values.begin(), high = *values.rbegin();
            for (int i = 1; steps && it->second.moves && i < 8; ++i) values.insert(low + (high - low) * float(i) / 8.f);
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
    };
    combine(true);
    if (looks.size() * (paint ? 2 : 1) > most + 1) combine(false);
    // The paint of a plain surface is a tint at run time. A surface that glows adds it in its graph.
    if (paint)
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
