#include "core/me_flare.h"

#include <cmath>
#include <cstring>

#include "core/field_row.h"
#include "core/world.h"

namespace amr {
bool lens_flares = false;

void me_flares(World& w, std::vector<MeFlare>& out) {
    out.clear();
    auto* type = w.linker().find_class("Engine.LensFlareSource");
    if (!type) return;
    enum { Component, Location, Rotation, Hidden };
    static FieldRows<4> actors{{{{"LensFlareComp", PropKind::Object}, {"Location", PropKind::Struct},
                                 {"Rotation", PropKind::Struct}, {"bHidden", PropKind::Bool}}}};
    enum { Template, Active, Color, Outer, Inner, Fudge, Radius, Hide };
    static FieldRows<8> parts{{{{"Template", PropKind::Object}, {"bIsActive", PropKind::Bool}, {"SourceColor", PropKind::Struct},
                                {"OuterCone", PropKind::Float}, {"InnerCone", PropKind::Float},
                                {"ConeFudgeFactor", PropKind::Float}, {"Radius", PropKind::Float},
                                {"HiddenGame", PropKind::Bool}}}};
    size_t cursor = 0;
    while (auto* actor = w.next_actor_of_class(type, &cursor)) {
        if (!w.is_live(actor)) continue;
        const FieldView<4> a(actors, w, actor, false);
        auto* component = a.link(Component);
        if (!component || !component->props || a.flag(Hidden)) continue;
        const FieldView<8> c(parts, w, component, false);
        auto* look = c.link(Template);
        if (!look || !c.flag(Active) || c.flag(Hide)) continue;
        MeFlare flare;
        flare.look = names().str(look->name);
        flare.owner = component;
        flare.at = a.place(Location);
        const auto turn = a.turn(Rotation);
        const float unit = 3.14159265358979323846f / 32768, pitch = turn.pitch * unit, yaw = turn.yaw * unit, roll = turn.roll * unit;
        flare.facing = {std::cos(pitch) * std::cos(yaw), std::cos(pitch) * std::sin(yaw), std::sin(pitch)};
        flare.up = {-std::cos(roll) * std::sin(pitch) * std::cos(yaw) - std::sin(roll) * std::sin(yaw),
                    -std::cos(roll) * std::sin(pitch) * std::sin(yaw) + std::sin(roll) * std::cos(yaw),
                    std::cos(roll) * std::cos(pitch)};
        apt::Value color = apt::property(component, "SourceColor");
        if (color.data && color.property->elem_size >= int(sizeof flare.color))
            std::memcpy(flare.color, color.data, sizeof flare.color);
        flare.outer_cone = c.number(Outer);
        flare.inner_cone = c.number(Inner);
        flare.cone_fudge = c.number(Fudge);
        flare.radius = c.number(Radius);
        out.push_back(std::move(flare));
    }
}
}  // namespace amr
