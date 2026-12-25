#pragma once
// A route does not know the windows that a level opens. Its player reads them for a while and closes them with the button
// that they show, on the console and on the host.
#include <cstdint>

#include "core/me_menus.h"

namespace amr {
class HintReader {
public:
    static constexpr int kFrames = 30;
    // The button of this frame, for MeMenus::keys.
    uint32_t button(const MeMenus& menus) {
        if (!menus.hint_open()) return frames_ = 0;
        return ++frames_ % kFrames ? 0u : uint32_t(MeMenuPad::Cross);  // again, if the scene was not ready for it
    }

private:
    int frames_ = 0;
};
}  // namespace amr
