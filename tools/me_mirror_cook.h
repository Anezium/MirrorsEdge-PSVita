#pragma once

// The parts of levels.mirror (vita/mirror_file.h) that the cook makes: the picture of the half cube, the short form of
// a material, and the frame of each vertex.
#include "core/mesh.h"
#include "host/me_aircraft.h"
#include "vita/mirror_file.h"
#include "vita/scene_file.h"

#include <array>
#include <vector>

namespace amr::me::mirror {

constexpr float kPower = 5;  // of the Fresnel term in the alpha of the picture

// The half of the cube in front of a surface, with its smaller levels.
inline std::vector<uint8_t> picture(const MeCubeImage& cube, int side, vita::MirrorSky& sky) {
    std::vector<float> level(size_t(side) * side * 4);
    constexpr int grid = 4;
    for (int y = 0; y < side; ++y) for (int x = 0; x < side; ++x) {
        float* to = &level[(size_t(y) * side + x) * 4];
        for (int j = 0; j < grid * grid; ++j) {
            float d[3];
            vita::mirror_direction((x + (j % grid + .5f) / grid) / side, (y + (j / grid + .5f) / grid) / side, d);
            const auto c = cube.sample({d[0], d[1], d[2]});
            for (int k = 0; k < 3; ++k) to[k] += c[k] / (grid * grid);
            to[3] += std::pow(1 - d[2], kPower) / (grid * grid);
        }
    }
    std::vector<uint8_t> out;
    sky.side = uint32_t(side);
    sky.levels = 0;
    for (; side >= 4; side /= 2) {
        ++sky.levels;
        std::vector<uint8_t> rgba(level.size());
        for (size_t i = 0; i < level.size(); ++i) {
            const float v = std::clamp(level[i], 0.f, 1.f);
            rgba[i] = uint8_t(std::lround((i % 4 < 3 ? std::sqrt(v) : v) * 255));
        }
        for (int b = 0; b < side * side / 16; ++b) {
            uint8_t alpha[16], colour[16][3];
            for (int i = 0; i < 16; ++i) {
                const size_t from = (size_t(b / (side / 4) * 4 + i / 4) * side + b % (side / 4) * 4 + i % 4) * 4;
                std::memcpy(colour[i], &rgba[from], 3);
                alpha[i] = rgba[from + 3];
            }
            out.resize(out.size() + 16);
            encode_bc3_alpha(alpha, &out[out.size() - 16]);
            encode_bc1_block(colour, &out[out.size() - 8]);
        }
        std::vector<float> half(level.size() / 4);
        for (int y = 0; y < side / 2; ++y) for (int x = 0; x < side / 2; ++x) for (int k = 0; k < 4; ++k)
            for (int n = 0; n < 4; ++n) half[(size_t(y) * (side / 2) + x) * 4 + k] += level[(size_t(y * 2 + n / 2) * side + x * 2 + n % 2) * 4 + k] / 4;
        level = std::move(half);
    }
    sky.bytes = uint32_t(out.size());
    return out;
}

// How a surface shows the light that it mirrors, for each texel and channel: `colour` is its picture, `amount` what it
// adds for a light of one more. `front` and `edge` are that amount seen straight on and along the surface, empty when
// the angle does not count. One line per channel stands for all texels.
struct Short { vita::MirrorLook look; float amount = 0, left = 0; };  // left: what the line misses, as a part of the amount
inline Short shorten(const std::vector<float>& colour, const std::vector<float>& amount, const std::vector<float>& front,
                     const std::vector<float>& edge, const float mean[3]) {
    Short s;
    double off = 0, all = 0, sums[3]{};
    const size_t n = amount.size() / 3;
    for (size_t k = 0; k < 3; ++k) {
        double x = 0, y = 0, xx = 0, xy = 0, yy = 0;
        for (size_t i = 0; i < n; ++i) {
            const double a = colour[i * 3 + k], b = amount[i * 3 + k];
            x += a, y += b, xx += a * a, xy += a * b, yy += b * b;
        }
        const double spread = n * xx - x * x, slope = spread > 1e-9 * n * n ? (n * xy - x * y) / spread : 0, zero = (y - slope * x) / n;
        s.look.at[k] = float(zero), s.look.by[k] = float(slope), s.look.mean[k] = mean[k];
        off += std::max(0., yy - zero * y - slope * xy), all += yy, sums[0] += y;
        s.amount = std::max(s.amount, float(y / n));
    }
    s.left = all > 0 ? float(std::sqrt(off / all)) : 0;
    if (!front.empty() && sums[0] > 0) {
        for (float v : front) sums[1] += v;
        for (float v : edge) sums[2] += v;
        s.look.front = float(sums[1] / sums[0]), s.look.angle = float((sums[2] - sums[1]) / sums[0]);
    }
    return s;
}

// The frame of each vertex of a draw: its normal from the scene, and the first axis along the U of its picture. The
// picture repeats with a positive factor, so this is the axis of the first channel wherever the picture uses it.
inline std::vector<vita::MirrorFrame> frames(const vita::SceneData& scene, const vita::SceneDraw& d) {
    std::vector<std::array<double, 6>> axes(d.vertex_count);
    const auto* v = scene.vertices.data() + d.first_vertex;
    for (uint32_t i = 0; i + 2 < d.index_count; i += 3) {
        const uint16_t* t = scene.indices.data() + d.first_index + i;
        double e[2][3], uv[2][2];
        for (int j = 0; j < 2; ++j) {
            const auto &a = v[t[0]], &b = v[t[j + 1]];
            e[j][0] = b.x - a.x, e[j][1] = b.y - a.y, e[j][2] = b.z - a.z;
            uv[j][0] = half_to_float(b.u) - half_to_float(a.u), uv[j][1] = half_to_float(b.v) - half_to_float(a.v);
        }
        const double area = uv[0][0] * uv[1][1] - uv[1][0] * uv[0][1], sign = area < 0 ? -1 : 1;
        if (area == 0) continue;
        for (int k = 0; k < 3; ++k) {
            const double x = (e[0][k] * uv[1][1] - e[1][k] * uv[0][1]) * sign, y = (e[1][k] * uv[0][0] - e[0][k] * uv[1][0]) * sign;
            for (int j = 0; j < 3; ++j) axes[t[j]][k] += x, axes[t[j]][k + 3] += y;
        }
    }
    std::vector<vita::MirrorFrame> out(d.vertex_count);
    for (uint32_t i = 0; i < d.vertex_count; ++i) {
        const double n[3] = {v[i].nx / 127.5 - 1, v[i].ny / 127.5 - 1, v[i].nz / 127.5 - 1};
        auto& a = axes[i];
        const auto unit = [](double* p) {
            const double size = std::sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]);
            if (size > 1e-12) for (int k = 0; k < 3; ++k) p[k] /= size;
            return size > 1e-12;
        };
        double m[3] = {n[0], n[1], n[2]};
        unit(m);
        const double along = a[0] * m[0] + a[1] * m[1] + a[2] * m[2];
        for (int k = 0; k < 3; ++k) a[k] -= along * m[k];
        if (!unit(a.data())) {  // no axis in the picture: any one does
            const int flat = std::fabs(m[0]) < .7 ? 0 : 1;
            for (int k = 0; k < 3; ++k) a[k] = (k == flat) - m[flat] * m[k];
            unit(a.data());
        }
        const double c[3] = {m[1] * a[2] - m[2] * a[1], m[2] * a[0] - m[0] * a[2], m[0] * a[1] - m[1] * a[0]};
        for (int k = 0; k < 3; ++k) {
            out[i].normal[k] = int8_t(std::lround(m[k] * 127));
            out[i].tangent[k] = int8_t(std::lround(a[k] * 127));
        }
        out[i].tangent[3] = c[0] * a[3] + c[1] * a[4] + c[2] * a[5] < 0 ? -127 : 127;
    }
    return out;
}

} // namespace amr::me::mirror
