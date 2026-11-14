// Render-only reference math; see docs/LIGHTING.md for provenance and limits.
#pragma once
#include <algorithm>
#include <cmath>
namespace amr { namespace vita {
inline float xbox_gamma_to_linear(float x) {
    x = std::clamp(x, 0.0f, 1.0f);
    const float scale = x >= 192.0f/255 ? 8 : x >= 96.0f/255 ? 4 : x >= 64.0f/255 ? 2 : 1;
    const float offset = scale == 8 ? -1024 : scale == 4 ? -256 : scale == 2 ? -64 : 0;
    const float v = x * (255 * scale) + offset;
    return (v + std::floor(v * (scale/1024))) / 1023;
}
inline float xbox_linear_to_gamma(float x) {
    x = std::clamp(x, 0.0f, 1.0f);
    const float scale = x >= 512.0f/1023 ? 8 : x >= 128.0f/1023 ? 4 : x >= 64.0f/1023 ? 2 : 1;
    const float offset = scale == 8 ? 128 : scale == 4 ? 64 : scale == 2 ? 32 : 0;
    return (std::floor(x * (1023/scale)) + offset) / 255;
}
inline float flat_directional_light(const float direction[3], const float scale[3]) {
    // Each RNM basis vector has z=1/sqrt(3); squared flat-normal weights = 1/3.
    return (direction[0]*scale[0] + direction[1]*scale[1] + direction[2]*scale[2]) / 3;
}
}} // namespace amr::vita
