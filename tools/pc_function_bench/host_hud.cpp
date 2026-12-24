// The effects of a hit on the screen: each write into a material is recorded, in its order.
#include <string>

#include "core/me_fade.h"
#include "host.h"
namespace amr {
inline void given_scalar(Object* instance, Name parameter, float value) {
    auto& b = *pcbench::current;
    if (instance != b.object("material")) throw std::runtime_error("another material");
    const std::string call = "scalar" + std::to_string(b.loose("event.scalars")++);
    b.loose(call + ".name") = uint32_t(parameter.index);
    b.number(call) = value;
}
}  // namespace amr
#define me_set_material_scalar given_scalar
#include "core/me_hud_effects.cpp"
#undef me_set_material_scalar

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
