#pragma once

#include <array>
#include <cmath>

#include "vita/alice_file.h"

namespace amr::vita {

// The visible aircraft uses one rigid bone for all of its windows.
// Motion is driven by WorldInfo.TimeSeconds and survives zone switches.
struct MeAircraftSurface {
    Mat4 glass_bone;
    std::array<float, 4> tail{}, main{};

    void update(double seconds) {
        const double u = -.5 * seconds;
        tail = {1.f, 0.f, float(u - std::floor(u)), 0.f};
        main = {float(std::cos(3. * seconds)), float(std::sin(3. * seconds)), 0.f, 0.f};
    }
};

}  // namespace amr::vita
