#include "me_scene_lamps.h"

#include <algorithm>
#include <cmath>

#include "field_row.h"
#include "world.h"

namespace amr {
namespace {
// FLinearColor of a colour byte, the way back from the byte that a colour track stores (PC 0x0045e400).
float linear(uint8_t code) {
    static const auto table = [] {
        std::array<float, 256> t;
        for (int i = 0; i < 256; ++i) t[size_t(i)] = std::pow(float(i) / 255.f, 2.2f);
        return t;
    }();
    return table[code];
}

enum Field { Enabled, Brightness, Colour, Radius, Falloff, Translation, Fields };
enum Cone { Inner, Outer, ConeFields };
}

void MeSceneLamps::remove(const ObjectSet& removed) {
    lamps_.erase(std::remove_if(lamps_.begin(), lamps_.end(), [&](const Lamp& l) { return removed.count(l.actor) != 0; }), lamps_.end());
    live_.clear();
}

void MeSceneLamps::update(World& w) {
    if (dirty_) {
        dirty_ = false;
        lamps_.clear();
        for (Object* actor : w.actors()) {
            if (!apt::is_a(actor, "PointLightMovable") && !apt::is_a(actor, "SpotLightMovable")) continue;
            const Object* component = w.get_object(actor, "LightComponent");
            if (component && !surface_) surface_ = me::channel_bits(component, {"BSP", "Static"});
            if (component) lamps_.push_back({actor, me::lighting_channels(component), me::lighting_channels(component, true)});
        }
    }
    live_.clear();
    if (lamps_.empty()) return;
    static FieldRows<3> actor_rows{{{{"LightComponent", PropKind::Object}, {"Location", PropKind::Struct},
                                     {"Rotation", PropKind::Struct}}}};
    static FieldRows<Fields> rows{{{{"bEnabled", PropKind::Bool}, {"Brightness", PropKind::Float},
                                        {"LightColor", PropKind::Struct}, {"Radius", PropKind::Float},
                                        {"FalloffExponent", PropKind::Float}, {"Translation", PropKind::Struct}}}};
    static FieldRows<ConeFields> cone_rows{{{{"InnerConeAngle", PropKind::Float}, {"OuterConeAngle", PropKind::Float}}}};
    for (const auto& lamp : lamps_) {
        Object* actor = lamp.actor;
        if (!w.is_live(actor)) continue;
        const auto* at = actor_rows.of(w, actor, false);
        Object* component = at ? at[0].link(actor) : nullptr;
        const auto* f = rows.of(w, component, false);
        if (!f || !f[Enabled].flag(component)) continue;
        me::PlacedLight l;
        l.radius = f[Radius].number(component);
        const float brightness = f[Brightness].number(component);
        const auto packed = f[Colour].read<std::array<uint8_t, 4>>(component);  // B, G, R, A
        for (size_t k = 0; k < 3; ++k) l.color[k] = linear(packed[2 - k]) * brightness;
        if (!(l.radius > 0) || !(std::max({l.color[0], l.color[1], l.color[2]}) > 0)) continue;
        l.falloff = f[Falloff].number(component);
        l.origin = at[1].read<Vec3>(actor);
        const auto turn = at[2].read<Rot3>(actor);
        const auto offset = f[Translation].read<Vec3>(component);
        float axis[3], side[3], up[3];
        rot_axes(turn.pitch, turn.yaw, turn.roll, axis, side, up);
        l.origin.x += offset.x * axis[0] + offset.y * side[0] + offset.z * up[0];
        l.origin.y += offset.x * axis[1] + offset.y * side[1] + offset.z * up[1];
        l.origin.z += offset.x * axis[2] + offset.y * side[2] + offset.z * up[2];
        l.direction = {axis[0], axis[1], axis[2]};
        if (const auto* cone = cone_rows.of(w, component, false)) {
            l.kind = me::PlacedLight::Kind::Spot;
            const float outer = std::clamp(cone[Outer].number(component), 0.f, 89.f);
            const float inner = std::clamp(cone[Inner].number(component), 0.f, outer);
            l.outer = std::cos(outer * 3.14159265f / 180);
            l.inner = std::cos(inner * 3.14159265f / 180);
        }
        l.channels = lamp.channels;
        l.composite = lamp.composite;
        l.movable = true;
        live_.push_back(l);
    }
}

}  // namespace amr
