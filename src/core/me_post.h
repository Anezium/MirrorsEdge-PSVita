#pragma once

#include <algorithm>
#include <string>

namespace amr {
class Linker;

struct MePost {
    static constexpr int segments = 15;
    float slope[segments + 1][3]{};
    float intercept[segments + 1][3]{};
    float low = 0, high = 0;

    // FTdToneMappingPixelShader samples a 16-entry point table at x * 15/16.
    // The last entry represents the endpoint, not another interpolation pair.
    float evaluate(float x, int channel) const {
        x = std::clamp(x, 0.f, 1.f);
        const int i = int(x * segments);
        return std::clamp(slope[i][channel] * x + intercept[i][channel], 0.f, 1.f);
    }
};

bool read_me_post(Linker& linker, const std::string& level, MePost& out, std::string& error);
}  // namespace amr
