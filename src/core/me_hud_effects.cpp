// What the screen shows when she is hit: the values of the TdHudEffect classes, tick by tick. Nothing is drawn here.
#include <algorithm>
#include <cstring>
#include <string>

#include "me_fade.h"
#include "names.h"
#include "props.h"
#include "vm.h"
#include "world.h"

namespace amr {
namespace {
// A strength that goes up, holds and goes down. Each effect has one, some have a second one.
struct Envelope {
    const char *settings, *in, *start, *peak, *out, *target, *current;
};
constexpr Envelope plain{"PPStrength", "PPFadeInTimer", "PPFadeInStart", "PPPeakDurationTimer", "PPFadeOutTimer",
                         "PPTargetStrength", "PPCurrentStrength"};
constexpr Envelope shock{"PPInstantShock", "PPIFadeInTimer", "PPIFadeInStart", "PPIPeakDurationTimer", "PPIFadeOutTimer",
                         "PPITargetStrength", "PPICurrentStrength"};
constexpr Envelope distortion{"PPDistortion", "PPDFadeInTimer", "PPDFadeInStart", "PPDPeakDurationTimer",
                              "PPDFadeOutTimer", "PPDTargetStrength", "PPDCurrentStrength"};
// The heavy grenade adds to the plain strength: it starts from there and keeps no strength of its own.
constexpr Envelope heavy{"PPStrengthHeavy", "PPFadeInTimerHeavy", "PPFadeInStartHeavy", "PPPeakDurationTimerHeavy",
                         "PPFadeOutTimerHeavy", "PPTargetStrengthHeavy", nullptr};
// The charge of the reaction time always starts from zero.
constexpr Envelope charged{"PPStrengthCharged", "PPFadeInTimerCharged", nullptr, "PPPeakDurationTimerCharged",
                           "PPFadeOutTimerCharged", "PPTargetStrengthCharged", "PPCurrentStrengthCharged"};

struct Settings {
    Name parameter;
    float in = 0.f, peak = 0.f, out = 0.f;
};
Settings settings_of(World& w, Object* effect, const Envelope& e) {
    auto* p = w.prop_of(effect, e.settings);
    auto* type = p && p->pk == PropKind::Struct ? prop_struct_type(p) : nullptr;
    if (!type) throw VmError{std::string("invalid HUD effect settings: ") + e.settings};
    const uint8_t* at = effect->props + p->offset;
    Settings s;
    auto read = [&](const char* name, void* out, int size) {
        auto* f = type->find_prop(names().make(name));
        if (!f || f->size() != size) throw VmError{std::string("invalid HUD effect settings: ") + name};
        std::memcpy(out, at + f->offset, size_t(size));
    };
    read("ParameterName", &s.parameter, sizeof s.parameter);
    read("FadeInDuration", &s.in, sizeof s.in);
    read("Duration", &s.peak, sizeof s.peak);
    read("FadeOutDuration", &s.out, sizeof s.out);
    return s;
}

// 0x00d0fd90 with zero tangents: from `from` at 0 to `to` at 1. The PC sums it in 53 bits.
double curve(float from, float to, float t) {
    const float t2 = t * t;
    const float t3 = t * t2;
    const double three = float(3. * t2), two = 2. * t3;
    return double(from) * ((two - three) + 1.) + double(to) * (three - two);
}

void begin(World& w, Object* effect, const Envelope& e, float strength) {
    const auto s = settings_of(w, effect, e);
    const float now = w.get_float(effect, e.current ? e.current : plain.current);
    w.set_float(effect, e.in, s.in);
    w.set_float(effect, e.peak, s.peak);
    w.set_float(effect, e.out, s.out);
    w.set_float(effect, e.start, now);
    w.set_float(effect, e.target, std::min(1.f, now + strength));
}

// Gives the strength of this tick. The heavy grenade adds it before it is rounded.
double step(World& w, Object* effect, const Envelope& e, const Settings& s, float dt) {
    const float target = w.get_float(effect, e.target);
    double value = 0.;
    auto count = [&](const char* timer, float duration, auto strength) {
        const float left = w.get_float(effect, timer);
        if (left <= 0.f || duration <= 0.f) return false;
        value = strength(left / duration);
        w.set_float(effect, timer, left - dt);
        return true;
    };
    const bool running =
        count(e.in, s.in, [&](float t) {
            const double up = curve(target, e.start ? w.get_float(effect, e.start) : 0.f, t);
            return up <= .001f ? double(.001f) : double(float(up));
        }) ||
        count(e.peak, s.peak, [&](float) { return double(target); }) ||
        count(e.out, s.out, [&](float t) { return curve(0.f, target, t); });
    if (e.current) {
        w.set_float(effect, e.current, float(value));
        if (!running) w.set_float(effect, e.target, 0.f);
    }
    return value;
}

float unit(float value) { return value >= 0.f ? std::min(1.f, value) : 0.f; }  // no number gives 0, as on the PC
void show(World& w, Object* effect, bool visible) {
    if (auto* pp = w.get_object(effect, "Effect")) w.set_bool(pp, "bShowInGame", visible);
}
void set_scalar(World& w, Object* effect, Name parameter, float value) {
    if (auto* instance = w.get_object(effect, "MaterialInstance")) me_set_material_scalar(instance, parameter, value);
}
Name direction_name(World& w, Object* effect) {
    auto* p = w.prop_of(effect, "DirectionName");
    Name name;
    std::memcpy(&name, effect->props + p->offset, sizeof name);
    return name;
}
bool has(World& w, Object* effect, const char* field) { return w.prop_of(effect, field) != nullptr; }

// 0x01262ab0.
void step_plain(World& w, Object* effect, float dt) {
    const auto s = settings_of(w, effect, plain);
    const float now = float(step(w, effect, plain, s, dt));
    set_scalar(w, effect, s.parameter, unit(now));
    show(w, effect, now > 0.f);
    if (!(now > 0.f)) w.set_bool(effect, "bIsActive", false);
}
void keep_shown(World& w, Object* effect) {
    show(w, effect, true);
    w.set_bool(effect, "bIsActive", true);
}

// 0x01262db0.
void step_charged(World& w, Object* effect, float dt) {
    const auto s = settings_of(w, effect, charged);
    const float now = float(step(w, effect, charged, s, dt));
    set_scalar(w, effect, s.parameter, now);
    if (now > 0.f) keep_shown(w, effect);
    else w.set_bool(effect, "bIsActive", false);
}
}  // namespace

// The slot 0x114 of the class: 0x01262a60, the taser 0x01262f80, a fall 0x01263220, a blow 0x012634b0, a grenade
// 0x01263530.
void me_start_hud_effect(World& w, Object* effect, float strength, float direction) {
    if (has(w, effect, "DirectionName")) set_scalar(w, effect, direction_name(w, effect), direction);
    if (has(w, effect, distortion.settings)) begin(w, effect, distortion, strength);
    if (has(w, effect, shock.settings)) begin(w, effect, shock, strength);
    const uint8_t type = has(w, effect, heavy.settings) ? w.get_byte(effect, "Type") : 0;
    if (type < 2) begin(w, effect, type ? heavy : plain, strength);
    w.set_bool(effect, "bIsActive", true);
}

// The slot 0x118 of the class.
void me_step_hud_effect(World& w, Object* effect, float dt) {
    if (has(w, effect, charged.settings)) return step_charged(w, effect, dt);
    if (has(w, effect, shock.settings)) {  // 0x01263020
        const auto s = settings_of(w, effect, shock);
        const float now = float(step(w, effect, shock, s, dt));
        set_scalar(w, effect, s.parameter, unit(now));
        step_plain(w, effect, dt);
        if (now > 0.f) keep_shown(w, effect);
    } else if (has(w, effect, distortion.settings)) {  // 0x012632e0
        const auto s = settings_of(w, effect, distortion);
        set_scalar(w, effect, s.parameter, float(step(w, effect, distortion, s, dt)));
        step_plain(w, effect, dt);
        if (w.get_float(effect, distortion.target) > 0.f) keep_shown(w, effect);
    } else if (has(w, effect, heavy.settings)) {  // 0x012648b0
        step_plain(w, effect, dt);
        const auto s = settings_of(w, effect, heavy);
        const double sum = step(w, effect, heavy, s, dt) + double(w.get_float(effect, plain.current));
        w.set_float(effect, plain.current, float(sum));
        if (sum > 0.) {
            set_scalar(w, effect, s.parameter, float(sum));
            keep_shown(w, effect);
        } else {
            show(w, effect, false);
            w.set_bool(effect, "bIsActive", false);
        }
    } else {
        step_plain(w, effect, dt);
    }
}

// 0x01263760. It goes down from the strength of the tick before, not from its target.
void me_step_saturation_effect(World& w, Object* effect, float dt) {
    const auto s = settings_of(w, effect, plain);
    float now = w.get_float(effect, plain.current);
    auto count = [&](const char* timer, float duration, const char* from, const char* to) {
        const float left = w.get_float(effect, timer);
        if (left <= 0.f || duration <= 0.f) return false;
        const float rest = std::max(0.f, left - dt);
        w.set_float(effect, timer, rest);
        now = float(curve(w.get_float(effect, from), w.get_float(effect, to), rest / duration));
        w.set_float(effect, plain.current, now);
        return true;
    };
    if (!count(plain.in, s.in, plain.target, plain.start)) count(plain.out, s.out, plain.target, plain.current);
    if (now > 0.f) set_scalar(w, effect, s.parameter, now);
    show(w, effect, now > 0.f);
    if (!(now > 0.f)) w.set_bool(effect, "bIsActive", false);
}

namespace {
bool shown(World& w, Object* effect) { return effect && w.get_bool(effect, "bShowInGame"); }
void show_effect(World& w, Object* effect, bool visible) {
    if (effect) w.set_bool(effect, "bShowInGame", visible);
}
void set_named(Object* instance, const char* parameter, float value) {
    if (instance) me_set_material_scalar(instance, names().make(parameter), value);
}

// 0x01262080: the picture of a death goes to black, and the health with it.
void step_death(World& w, Object* manager, float dt) {
    auto* instance = w.get_object(manager, "DeathEffectMaterialInstance");
    const float amount = w.get_float(manager, "DeathEffectSpeed") * dt + me_material_scalar(w, instance, "DeathAmount");
    set_named(instance, "DeathAmount", std::min(1.f, amount));
    if (!w.get_bool(manager, "bEnableHealthEffect")) return;
    show_effect(w, w.get_object(manager, "HealthEffect"), true);
    set_named(w.get_object(manager, "HealthEffectMaterialInstance"), "Health", 0.f);
}

// 0x01261e00: a hit takes the distance out of focus.
void step_hit_blur(World& w, Object* manager, float dt) {
    auto* focus = w.get_object(manager, "DOFAndBloomPP");
    if (!focus) return;
    const float most = w.get_float(manager, "HitEffectMaxFarBlurAmount"), place = w.get_float(manager, "HitEffectFocusDistance");
    const auto blur = [&](double value) { w.set_float(focus, "MaxFarBlurAmount", float(value)); };
    const auto at = [&](double value) { w.set_float(focus, "FocusDistance", float(value)); };
    const float in = w.get_float(manager, "HitEffectBlurFadeInTimer"), rise = w.get_float(manager, "HitEffectBlurFadeInDuration");
    if (in > 0.f && rise > 0.f) {
        const double up = curve(most, w.get_float(manager, "HitEffectBlurFadeInStart"), in / rise);
        blur(up <= .001f ? double(.001f) : up);
        const float left = in - dt;
        w.set_float(manager, "HitEffectBlurFadeInTimer", left);
        return at(curve(place, w.get_float(manager, "HitEffectFocusDistanceStart"), left / rise));
    }
    if (const float left = w.get_float(manager, "HitEffectBlurTimer"); left > 0.f) {
        blur(most);
        w.set_float(manager, "HitEffectBlurTimer", left - dt);
        return at(place);
    }
    const float out = w.get_float(manager, "HitEffectBlurFadeOutTimer"), fall = w.get_float(manager, "HitEffectBlurFadeOutDuration");
    if (!(out > 0.f && fall > 0.f)) return;
    blur(curve(0.f, most, out / fall));
    w.set_float(manager, "HitEffectBlurFadeOutTimer", out - dt);
    auto* cls = w.linker().find_class("Engine.DOFAndBloomEffect");
    at(curve(w.get_float(cls->cdo, "FocusDistance"), place, (out - dt) / fall));
}

// 0x01262030.
void step_impacts(World& w, Object* manager, float dt) {
    auto* list = w.prop_of(manager, "HudImpactEffects");
    if (!list || list->pk != PropKind::Array) return;
    ScriptArray effects{};
    std::memcpy(&effects, manager->props + list->offset, sizeof effects);
    for (int i = 0; effects.data && i < effects.num; ++i) {
        auto* effect = static_cast<Object* const*>(effects.data)[i];
        if (effect && w.get_bool(effect, "bEnablePPEffect") && w.get_bool(effect, "bIsActive")) me_step_hud_effect(w, effect, dt);
    }
}

// 0x01261be0: the colours that she loses with her health, and the wave of a hit on top.
void step_health(World& w, Object* manager, float dt) {
    constexpr Envelope health{"PPHealthSaturationSettings", "PPHSSFadeInTimer", "PPHSSFadeInStart", "PPHSSPeakDurationTimer",
                              "PPHSSFadeOutTimer", "PPHSSTargetStrength", "PPHSSCurrentStrength"};
    auto* pawn = w.get_object(manager, "ThePlayerPawn");
    int left = 0;
    std::memcpy(&left, pawn->props + w.prop_of(pawn, "Health")->offset, sizeof left);
    show_effect(w, w.get_object(manager, "HealthEffect"), left < 100);
    if (left >= 100) return;
    auto* instance = w.get_object(manager, "HealthEffectMaterialInstance");
    set_named(instance, "Health", float(left) * .01f);
    const auto s = settings_of(w, manager, health);
    const float strength = float(step(w, manager, health, s, dt));
    if (instance) me_set_material_scalar(instance, s.parameter, strength);
}

// 0x01262ca0: how much time is slowed, and what she aims at.
void step_reaction_time(World& w, Object* effect, float time_dilation) {
    if (!w.get_bool(effect, "bEnablePPEffect")) return;
    const float strength = std::clamp(1.f - time_dilation, 0.f, 1.f);
    w.set_float(effect, "PPCurrentStrength", strength);
    auto* pp = w.get_object(effect, "Effect");
    if (!(strength > 0.f)) {
        show_effect(w, pp, false);
        w.set_float(effect, "UsedTargetingDistance", -1.f);
        return;
    }
    float used = w.get_float(effect, "NormalizedTargetingDistance");
    if (const float before = w.get_float(effect, "UsedTargetingDistance"); !(before < 0.f))
        used = (used - before) * w.get_float(effect, "TargetingDistanceFilter") + before;
    w.set_float(effect, "UsedTargetingDistance", used);
    auto* instance = w.get_object(effect, "MaterialInstance");
    if (instance) me_set_material_scalar(instance, settings_of(w, effect, plain).parameter, strength);
    set_named(instance, "FXFScreen_PlayerAimingDistance", used);
    show_effect(w, pp, true);
}

// 0x01264300. The focus of the camera is kept while the time is slow, and given back after.
void step_slow_time(World& w, Object* manager, float dt) {
    auto* effect = w.get_object(manager, "ReactionTimeEffect");
    auto* focus = w.get_object(manager, "DOFAndBloomPP");
    if (!effect) return;
    const auto give = [&](Object* to, const char* name, Object* from, const char* value) {
        if (to && from) w.set_float(to, name, w.get_float(from, value));
    };
    if (w.get_bool(manager, "bReactionTimeActivated")) {
        if (!shown(w, w.get_object(effect, "Effect"))) {
            give(effect, "MaxNearBlurAmountBackUp", focus, "MaxNearBlurAmount");
            give(effect, "MaxFarBlurAmountBackUp", focus, "MaxFarBlurAmount");
        }
        step_reaction_time(w, effect, w.get_float(w.get_object(w.get_object(manager, "ThePlayerPawn"), "WorldInfo"), "TimeDilation"));
        give(focus, "MaxNearBlurAmount", effect, "DOFMaxNearBlurAmount");
        give(focus, "MaxFarBlurAmount", effect, "DOFMaxFarBlurAmount");
        if (focus) w.set_float(focus, "FocusDistance", w.get_float(w.get_object(manager, "TheHUD"), "TargetingMaxDistance") * w.get_float(effect, "UsedTargetingDistance"));
    } else if (w.get_bool(effect, "bIsActive")) {
        me_step_hud_effect(w, effect, dt);
    } else if (auto* pp = w.get_object(effect, "Effect"); shown(w, pp)) {
        show_effect(w, pp, false);
        give(focus, "MaxNearBlurAmount", effect, "MaxNearBlurAmountBackUp");
        give(focus, "MaxFarBlurAmount", effect, "MaxFarBlurAmountBackUp");
    }
}
}  // namespace

// 0x01265490. An effect that the chain does not hold is off. Not here: 0x01262260, which places the sparks of a hit
// in front of the camera; ours makes no such sparks yet.
void me_step_hud_effects(World& w, Object* hud, float dt, float real) {
    auto* manager = w.get_object(hud, "EffectManager");
    if (!manager) return;
    const auto on = [&](const char* name) { return w.get_bool(manager, name); };
    w.set_float(manager, "SpazzElapse", std::max(0.f, w.get_float(manager, "SpazzElapse") - dt));
    if (on("bEnableDeathEffect") && shown(w, w.get_object(manager, "DeathEffect"))) step_death(w, manager, dt);
    auto* saturation = w.get_object(manager, "SaturationEffect");
    if (saturation && on("bEnableSaturationEffect") && w.get_bool(saturation, "bEnablePPEffect") && w.get_bool(saturation, "bIsActive"))
        me_step_saturation_effect(w, saturation, real);
    if (!w.get_object(manager, "ThePlayerPawn")) return;
    if (on("bEnableHitEffect")) {
        if (on("bEnableHitEffectBlur")) step_hit_blur(w, manager, dt);
        if (on("bEnableHitEffectPP")) step_impacts(w, manager, dt);
    }
    if (on("bEnableHealthEffect")) step_health(w, manager, dt);
    if (on("bEnableReactionTimeEffect")) step_slow_time(w, manager, dt);
}
}  // namespace amr
