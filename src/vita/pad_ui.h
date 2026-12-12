// UI receives the physical stick directions even when gameplay input is captured.
#pragma once

#include "core/player.h"
#include "core/ui_bridge.h"

namespace amr::vita {

inline uint32_t pad_ui_buttons(uint32_t held, int lx, int ly, int rx, int ry, bool start) {
    constexpr struct { UiButton ui; uint32_t pad; } bindings[] = {
        {UiButton::Accept, kLivePadCross}, {UiButton::Back, kLivePadCircle},
        {UiButton::Select, kLivePadSelect}, {UiButton::Left, kLivePadDpadLeft},
        {UiButton::Right, kLivePadDpadRight}, {UiButton::Up, kLivePadDpadUp},
        {UiButton::Down, kLivePadDpadDown}, {UiButton::LeftShoulder, kLivePadL},
        {UiButton::RightShoulder, kLivePadR}, {UiButton::Top, kLivePadTriangle},
        {UiButton::LeftFace, kLivePadSquare}
    };
    uint32_t result = start ? ui_button(UiButton::Start) : 0;
    for (const auto& binding : bindings)
        if (held & binding.pad) result |= ui_button(binding.ui);
    const auto stick = [&](int value, UiButton low, UiButton high) {
        if (value < 90) result |= ui_button(low);
        if (value > 166) result |= ui_button(high);
    };
    stick(lx, UiButton::MoveLeft, UiButton::MoveRight);
    stick(ly, UiButton::MoveUp, UiButton::MoveDown);
    stick(rx, UiButton::CameraLeft, UiButton::CameraRight);
    stick(ry, UiButton::CameraUp, UiButton::CameraDown);
    return result;
}

} // namespace amr::vita
