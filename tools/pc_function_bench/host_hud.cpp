// The effects of a hit on the screen: each write into a material is recorded, in its order.
#include <string>

#include "core/me_fade.h"
#include "core/names.h"
#include "host.h"
namespace amr {
inline void given_scalar(Object* instance, Name parameter, float value) {
    auto& b = *pcbench::current;
    const std::string call = "scalar" + std::to_string(b.loose("event.scalars")++);
    if (b.objects.count("dying")) {
        uint32_t which = 0;
        for (const char* label : {"material", "dying", "health", "slow"}) {
            if (instance == b.object(label)) b.loose(call + ".on") = which;
            ++which;
        }
        const auto& text = names().str(parameter);  // the names that the function makes itself
        const auto own = text == "DeathAmount" ? 0x51u : text == "Health" ? 0x52u : text == "FXFScreen_PlayerAimingDistance" ? 0x53u : 0u;
        b.loose(call + ".name") = own ? own : uint32_t(parameter.index);
        b.number(call) = value;
        return;
    } else if (instance != b.object("material")) {
        throw std::runtime_error("another material");
    }
    b.loose(call + ".name") = uint32_t(parameter.index);
    b.number(call) = value;
}
inline float given_amount(World&, Object* instance, const char*) {
    auto& b = *pcbench::current;
    return instance == b.object("dying") ? b.number("death") : 0.f;
}
}  // namespace amr
#define me_material_scalar given_amount
#define me_set_material_scalar given_scalar
#include "core/me_hud_effects.cpp"
#undef me_set_material_scalar
#undef me_material_scalar

using namespace amr;
using pcbench::Bench;
namespace {
const pcbench::Register start("hud_start", [](Bench& b) {
    return [&b] { me_start_hud_effect(b.world, b.object("self"), b.number("strength"), b.number("second")); };
});
const pcbench::Register tick("hud_step", [](Bench& b) {
    return [&b] { me_step_hud_effect(b.world, b.object("self"), b.number("dt")); };
});
const pcbench::Register saturation("hud_saturation", [](Bench& b) {
    return [&b] { me_step_saturation_effect(b.world, b.object("self"), b.number("dt")); };
});
}  // namespace

// Every full-screen effect of the manager in one tick.
namespace {
const pcbench::Register all("hud_effects", [](Bench& b) {
    return [&b] { me_step_hud_effects(b.world, b.object("hud"), b.number("dt"), b.number("real")); };
});
}  // namespace
