#pragma once

// The parts of levels.mirror (vita/mirror_file.h) that the cook makes: the picture and the look of a material, and the
// frame of each vertex.
#include "core/mesh.h"
#include "host/bc1_encode.h"
#include "host/me_aircraft.h"
#include "vita/mirror_file.h"
#include "vita/scene_file.h"

#include <algorithm>
#include <array>
#include <functional>
#include <vector>

namespace amr::me::mirror {

// The half of the cube in front of a surface: the light from each direction, and how much the surface faces the eye.
struct Half { int side = 0; std::vector<std::array<float, 4>> pixels; };
inline Half half_of(const MeCubeImage& cube, int side) {
    Half h{side, std::vector<std::array<float, 4>>(size_t(side) * side)};
    constexpr int grid = 4;
    for (int y = 0; y < side; ++y) for (int x = 0; x < side; ++x) {
        auto& to = h.pixels[size_t(y) * side + x];
        for (int j = 0; j < grid * grid; ++j) {
            float d[3];
            vita::mirror_direction((x + (j % grid + .5f) / grid) / side, (y + (j / grid + .5f) / grid) / side, d);
            const auto c = cube.sample({d[0], d[1], d[2]});
            for (int k = 0; k < 3; ++k) to[k] += c[k] / (grid * grid);
            to[3] += d[2] / (grid * grid);
        }
    }
    return h;
}

// What some places of a surface show, one after the other, when it mirrors this light and faces the eye by this cosine.
using Answer = std::function<void(const std::array<float, 4>&, std::vector<float>&)>;

// The picture of what a material shows for each direction, so that any power, tint or Fresnel term of its own is in it.
struct Seen {
    vita::MirrorLook look;
    vita::MirrorSky sky;
    std::vector<uint8_t> bytes;
    float moves = 0;  // how far the surface goes from its mean, over all directions
    float left = 0;   // what one line for all places misses, as a part of that
};
// `baked`: the same places as the picture of the surface has them.
inline Seen see(const Half& half, const Answer& answer, const std::vector<float>& baked) {
    Seen s;
    const size_t places = baked.size() / 3, pixels = half.pixels.size();
    std::vector<float> level(pixels * 3), now;
    std::vector<double> with(baked.size()), sum(baked.size());
    double shown[3]{}, square[3]{};
    size_t some = 0;
    for (size_t i = 0; i < pixels; ++i) {
        answer(half.pixels[i], now);
        for (size_t j = 0; j < now.size(); ++j) level[i * 3 + j % 3] += now[j] / places;
        // One pixel of 16 says how each place follows the mean of them all.
        if (i % size_t(half.side) % 4 || i / size_t(half.side) % 4) continue;
        ++some;
        for (int k = 0; k < 3; ++k) shown[k] += level[i * 3 + k], square[k] += double(level[i * 3 + k]) * level[i * 3 + k];
        for (size_t j = 0; j < now.size(); ++j) sum[j] += now[j], with[j] += double(now[j]) * level[i * 3 + j % 3];
    }
    double off = 0, all = 0;
    for (size_t k = 0; k < 3; ++k) {
        float low = INFINITY, high = 0, mean = 0;
        for (size_t i = 0; i < pixels; ++i) low = std::min(low, level[i * 3 + k]), high = std::max(high, level[i * 3 + k]);
        const float scale = std::max(high - low, 1e-6f);
        for (size_t i = 0; i < pixels; ++i) level[i * 3 + k] = (level[i * 3 + k] - low) / scale;
        const double spread = square[k] / some - shown[k] / some * shown[k] / some;
        s.moves = std::max(s.moves, float(std::sqrt(std::max(0., spread))));
        double x = 0, y = 0, xx = 0, xy = 0, yy = 0;
        for (size_t i = 0; i < places; ++i) {
            const double a = baked[i * 3 + k], b = spread > 1e-12 ? (with[i * 3 + k] / some - sum[i * 3 + k] / some * shown[k] / some) / spread : 1;
            x += a, y += b, xx += a * a, xy += a * b, yy += b * b;
        }
        const double n = double(places), wide = n * xx - x * x, slope = wide > 1e-9 * n * n ? (n * xy - x * y) / wide : 0, zero = (y - slope * x) / n;
        mean = float(x / n);
        off += std::max(0., yy - zero * y - slope * xy) * spread, all += yy * spread;
        s.look.at[k] = float(zero) * scale, s.look.by[k] = float(slope) * scale, s.look.mean[k] = (mean - low) / scale;
    }
    s.left = all > 0 ? float(std::sqrt(off / all)) : 0;
    int side = half.side;
    s.sky.side = uint32_t(side);
    for (; side >= 4; side /= 2) {
        ++s.sky.levels;
        for (int b = 0; b < side * side / 16; ++b) {
            uint8_t colour[16][3];
            for (int i = 0; i < 16; ++i) for (int k = 0; k < 3; ++k)
                colour[i][k] = uint8_t(std::lround(std::sqrt(std::clamp(level[(size_t(b / (side / 4) * 4 + i / 4) * side + b % (side / 4) * 4 + i % 4) * 3 + k], 0.f, 1.f)) * 255));
            s.bytes.resize(s.bytes.size() + 8);
            encode_bc1_block(colour, &s.bytes[s.bytes.size() - 8]);
        }
        std::vector<float> next(level.size() / 4);
        for (int y = 0; y < side / 2; ++y) for (int x = 0; x < side / 2; ++x) for (int k = 0; k < 3; ++k)
            for (int n = 0; n < 4; ++n) next[(size_t(y) * (side / 2) + x) * 3 + k] += level[(size_t(y * 2 + n / 2) * side + x * 2 + n % 2) * 3 + k] / 4;
        level = std::move(next);
    }
    s.sky.bytes = uint32_t(s.bytes.size());
    return s;
}

// The frame of a vertex: its normal, the axis along U of the first channel, and on which side of both V lies.
inline vita::MirrorFrame turn(const double normal[3], const double tangent[3], float hand) {
    const auto unit = [](double* p) {
        const double size = std::sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]);
        if (size > 1e-12) for (int k = 0; k < 3; ++k) p[k] /= size;
        return size > 1e-12;
    };
    double m[3] = {normal[0], normal[1], normal[2]}, a[3] = {tangent[0], tangent[1], tangent[2]};
    if (!unit(m)) m[2] = 1;
    const double along = a[0] * m[0] + a[1] * m[1] + a[2] * m[2];
    for (int k = 0; k < 3; ++k) a[k] -= along * m[k];
    if (!unit(a)) {  // no axis in the mesh: any one does
        const int flat = std::fabs(m[0]) < .7 ? 0 : 1;
        for (int k = 0; k < 3; ++k) a[k] = (k == flat) - m[flat] * m[k];
        unit(a);
    }
    const double c[3] = {m[1] * a[2] - m[2] * a[1], m[2] * a[0] - m[0] * a[2], m[0] * a[1] - m[1] * a[0]};
    // The turn whose columns are tangent, c and normal, from its largest part.
    const double r[3][3] = {{a[0], c[0], m[0]}, {a[1], c[1], m[1]}, {a[2], c[2], m[2]}};
    const double four[4] = {1 + r[0][0] - r[1][1] - r[2][2], 1 - r[0][0] + r[1][1] - r[2][2], 1 - r[0][0] - r[1][1] + r[2][2], 1 + r[0][0] + r[1][1] + r[2][2]};
    const int big = int(std::max_element(four, four + 4) - four);
    double q[4];
    q[big] = std::sqrt(std::max(0., four[big])) / 2;
    const double part = 1 / (4 * q[big]);
    if (big == 3) for (int k = 0; k < 3; ++k) q[k] = (r[(k + 2) % 3][(k + 1) % 3] - r[(k + 1) % 3][(k + 2) % 3]) * part;
    else {
        const int j = (big + 1) % 3, k = (big + 2) % 3;
        q[3] = (r[k][j] - r[j][k]) * part;
        q[j] = (r[j][big] + r[big][j]) * part;
        q[k] = (r[k][big] + r[big][k]) * part;
    }
    const double side = hand < 0 ? -1 : 1, way = q[3] < 0 ? -side : side;
    vita::MirrorFrame out;
    for (int k = 0; k < 4; ++k) out.turn[k] = int8_t(std::lround(q[k] * way * 127));
    if (!out.turn[3]) out.turn[3] = int8_t(side);
    return out;
}

} // namespace amr::me::mirror
