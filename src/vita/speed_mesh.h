// The screen in two parts for the blur of a fast run: an ellipse in the middle, where the blur has no length, and rings
// around it. Only the rings run the program of the blur, and their corners hold the length of its line.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace amr { namespace vita {
struct SpeedMesh {
    static constexpr int steps = 24, rings = 3;  // steps: a multiple of 8, so the corners of the screen are in it
    struct Point { float x, y, line, u, v; };
    std::array<Point, (rings + 1) * steps + 1> points;           // from the ellipse to the border, then the middle
    std::array<uint16_t, 3 * steps + 6 * steps * rings> indices;  // first the middle, 3 * steps, then the rings

    // The pixel shader of TdMotionBlurPostProcess, for an amount of 1. x and y go from -1 to 1, y up. Only the part of the
    // direction along y counts: its shader keeps one number for both ways.
    static float line(float x, float y) {
        const float far = std::sqrt(x * x + y * y);
        return far > 0 ? std::clamp(std::pow(far, .1f) - .95f, 0.f, .07f) * y / far : 0.f;
    }

    SpeedMesh() {
        // The blur starts where pow(d, .1) reaches .95; d is 1 at the middle of a border.
        const float radius[rings] = {std::pow(.95f, 10.f), .75f, .95f};
        for (int i = 0; i < steps; ++i) {
            const float angle = 6.28318531f * i / steps, c = std::cos(angle), s = std::sin(angle);
            for (int k = 0; k <= rings; ++k) {
                const float out = k < rings ? radius[k] : 1 / std::max(std::fabs(c), std::fabs(s));
                points[k * steps + i] = point(c * out, s * out);
            }
            points[i].line = 0;
            const int next = (i + 1) % steps;
            const int fan[3] = {(rings + 1) * steps, i, next};
            std::copy_n(fan, 3, &indices[3 * i]);
            for (int k = 0; k < rings; ++k) {
                const int in = k * steps, out = in + steps;
                const int quad[6] = {in + i, out + i, out + next, in + i, out + next, in + next};
                std::copy_n(quad, 6, &indices[3 * steps + 6 * (k * steps + i)]);
            }
        }
        points[(rings + 1) * steps] = point(0, 0);
    }

private:
    // Steps of 1/1024: a 16-bit float holds them all, so no pixel of the scene moves.
    static Point point(float x, float y) {
        const float u = std::round((x + 1) * 512) / 1024, v = std::round((1 - y) * 512) / 1024;
        x = u * 2 - 1, y = 1 - v * 2;
        return {x, y, line(x, y), u, v};
    }
};
}}  // namespace amr::vita
