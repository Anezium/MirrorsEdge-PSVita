#include "me_fade.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>

#include "linker.h"
#include "names.h"
#include "player.h"
#include "props.h"
#include "vm.h"
#include "world.h"

namespace amr {
#ifdef __vita__
bool white_fades_off = false;
#else
bool white_fades_off = std::getenv("ME_WHITE_FADES_OFF") != nullptr;
#endif

namespace {
Object* fading_hud(World& w) {
    auto* player = w.local_player();
    auto* hud = player ? w.get_object(player->controller(), "myHUD") : nullptr;
    return w.get_object(hud, "FadeEffect") ? hud : nullptr;
}

// A colour that no script has set stays the one of the material, black.
void read_color(World& w, Object* instance, float out[3]) {
    auto* list = w.prop_of(instance, "VectorParameterValues");
    auto* inner = list && list->pk == PropKind::Array ? prop_inner(list) : nullptr;
    auto* row = inner && inner->pk == PropKind::Struct ? prop_struct_type(inner) : nullptr;
    auto* name = row ? row->find_prop(names().make("ParameterName")) : nullptr;
    auto* value = row ? row->find_prop(names().make("ParameterValue")) : nullptr;
    if (!name || !value || name->pk != PropKind::Name || value->elem_size != 4 * int(sizeof(float))) return;
    ScriptArray values{};
    std::memcpy(&values, instance->props + list->offset, sizeof values);
    const auto key = names().make("FadeColor");
    for (int i = 0; values.data && i < values.num; ++i) {
        const auto* at = static_cast<const uint8_t*>(values.data) + size_t(i) * prop_element_stride(inner);
        Name current;
        std::memcpy(&current, at + name->offset, sizeof current);
        if (current == key) std::memcpy(out, at + value->offset, 3 * sizeof *out);
    }
}
}  // namespace

float MeScreenFade::power() const { return amount * std::sqrt(amount); }

void MeScreenFade::apply(float rgb[3]) const {
    if (amount <= 0.f) return;
    float distance = 0.f, away[3];
    for (int i = 0; i < 3; ++i) {
        away[i] = color[i] - rgb[i];
        distance += away[i] * away[i];
    }
    // Colours close to the one of the fade go first.
    const float near = std::clamp((1.f - std::clamp(.577f * distance, 0.f, 1.f)) * gain(), 0.f, 1.f);
    const float p = power(), step = near + p * (p - near);
    for (int i = 0; i < 3; ++i) rgb[i] += away[i] * step;
}

void me_give_fade_effect(World& w, Vm& vm, Object* local_player) {
    if (white_fades_off) return;
    auto make = [&](const char* type, Object* outer, const char* name) {
        auto* cls = vm.linker().find_class(type);
        auto* object = cls ? vm.new_object(cls, outer, names().make(name)) : nullptr;
        if (!object) throw VmError{std::string("cannot make ") + type};
        return object;
    };
    auto* chain = make("Engine.PostProcessChain", local_player, "FX_PostProcess");
    auto* effect = make("Engine.MaterialEffect", chain, "FadeInEffect");
    auto* name = w.prop_of(effect, "EffectName");
    auto* list = w.prop_of(chain, "Effects");
    auto* inner = list && list->pk == PropKind::Array ? prop_inner(list) : nullptr;
    if (!name || name->pk != PropKind::Name || !inner || inner->pk != PropKind::Object)
        throw VmError{"unexpected post process chain"};
    const auto key = names().make("FadeInEffect");
    std::memcpy(effect->props + name->offset, &key, sizeof key);
    ScriptArray effects{};
    array_resize(effects, 1, prop_element_stride(inner));
    if (effects.num != 1) throw VmError{"post process chain allocation failed"};
    std::memcpy(effects.data, &effect, sizeof effect);
    std::memcpy(chain->props + list->offset, &effects, sizeof effects);
    note_reference(chain, effect);
    w.set_object(local_player, "PlayerPostProcess", chain);
}

MeScreenFade me_screen_fade(World& w) {
    MeScreenFade fade;
    if (white_fades_off) return fade;
    // 0x011c6040 plays LoadingSimple.bik, white, over the reload of 0x011c6360.
    if (w.get_bool(w.world_info(), "bReloadScriptLevels")) return {1.f, {1.f, 1.f, 1.f}, true};
    auto* hud = fading_hud(w);
    if (!hud || !w.get_bool(w.get_object(hud, "FadeEffect"), "bShowInGame")) return fade;
    // The material has the value of the last tick. A respawn sets only this one.
    const float t = std::clamp(w.get_float(hud, "FadeAmount"), 0.f, 1.f);
    fade.amount = 1.f - t * t * (3.f - 2.f * t);
    if (fade.amount > 0.f) read_color(w, w.get_object(hud, "FadeEffectMaterialInstance"), fade.color);
    return fade;
}

bool me_fade_node_follows_hud(World& w, Object* node) {
    return !white_fades_off && fading_hud(w) && w.get_object(node, "PlayerPawn") && w.get_object(node, "TargetDisplay");
}

void me_restart_start_fade(World& w) {
    auto* hud = fading_hud(w);
    if (!hud || white_fades_off) return;
    auto* defaults = w.linker().find_class("TdGame.TdHUD")->cdo;
    const float seconds = w.get_float(defaults, "FadeInTime");
    const bool full = true;
    w.event_parms(hud, "TriggerCustomColorFadeIn", [&](Function* fn, uint8_t* args) {
        // The colour stays zero: PostBeginPlay sets none, and this is the default of the material.
        if (auto* p = fn->find_prop(names().make("Time"))) std::memcpy(args + p->offset, &seconds, sizeof seconds);
        if (auto* p = fn->find_prop(names().make("bForceFullFadeAmount"))) bool_set(p, args + p->offset, full);
    });
}

}  // namespace amr
