#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace amr {

// Opaque BC1 block: endpoints on the principal axis of the block's colours,
// refined once by least squares, four-colour mode.
inline void encode_bc1_block(const uint8_t px[16][3], uint8_t out[8]) {
    float mean[3] = {0, 0, 0};
    for (int i = 0; i < 16; ++i)
        for (int k = 0; k < 3; ++k) mean[k] += px[i][k] / 16.0f;
    float cov[6] = {0, 0, 0, 0, 0, 0};
    for (int i = 0; i < 16; ++i) {
        const float d[3] = {px[i][0] - mean[0], px[i][1] - mean[1], px[i][2] - mean[2]};
        cov[0] += d[0] * d[0]; cov[1] += d[0] * d[1]; cov[2] += d[0] * d[2];
        cov[3] += d[1] * d[1]; cov[4] += d[1] * d[2]; cov[5] += d[2] * d[2];
    }
    float axis[3] = {0.577f, 0.577f, 0.577f};
    for (int iter = 0; iter < 8; ++iter) {
        const float a[3] = {cov[0] * axis[0] + cov[1] * axis[1] + cov[2] * axis[2],
                            cov[1] * axis[0] + cov[3] * axis[1] + cov[4] * axis[2],
                            cov[2] * axis[0] + cov[4] * axis[1] + cov[5] * axis[2]};
        const float len = std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
        if (len < 1e-6f) break;
        for (int k = 0; k < 3; ++k) axis[k] = a[k] / len;
    }
    float lo = 1e30f, hi = -1e30f;
    for (int i = 0; i < 16; ++i) {
        const float t = (px[i][0] - mean[0]) * axis[0] + (px[i][1] - mean[1]) * axis[1] +
                        (px[i][2] - mean[2]) * axis[2];
        lo = std::min(lo, t);
        hi = std::max(hi, t);
    }
    float e0[3], e1[3];
    for (int k = 0; k < 3; ++k) {
        e0[k] = mean[k] + axis[k] * hi;
        e1[k] = mean[k] + axis[k] * lo;
    }
    auto quantize = [](const float c[3]) {
        auto q = [](float v, int bits) {
            const int top = (1 << bits) - 1;
            return std::clamp(int(std::lround(std::clamp(v, 0.f, 255.f) * float(top) / 255.f)), 0, top);
        };
        return uint16_t(q(c[0], 5) << 11 | q(c[1], 6) << 5 | q(c[2], 5));
    };
    auto expand = [](uint16_t c, int out[3]) {
        const int r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
        out[0] = (r << 3) | (r >> 2);
        out[1] = (g << 2) | (g >> 4);
        out[2] = (b << 3) | (b >> 2);
    };
    uint16_t c0 = 0, c1 = 0;
    uint32_t bits = 0;
    for (int pass = 0; pass < 2; ++pass) {
        c0 = quantize(e0);
        c1 = quantize(e1);
        if (c0 < c1) std::swap(c0, c1);
        int p[4][3];
        expand(c0, p[0]);
        expand(c1, p[1]);
        for (int k = 0; k < 3; ++k) {
            p[2][k] = (2 * p[0][k] + p[1][k]) / 3;
            p[3][k] = (p[0][k] + 2 * p[1][k]) / 3;
        }
        bits = 0;
        int index[16];
        for (int i = 0; i < 16; ++i) {
            int best = 0, best_d = 1 << 30;
            for (int j = 0; j < (c0 == c1 ? 1 : 4); ++j) {
                int d = 0;
                for (int k = 0; k < 3; ++k) d += (px[i][k] - p[j][k]) * (px[i][k] - p[j][k]);
                if (d < best_d) {
                    best_d = d;
                    best = j;
                }
            }
            index[i] = best;
            bits |= uint32_t(best) << (2 * i);
        }
        if (pass == 1 || c0 == c1) break;
        // Least-squares endpoints for the chosen palette weights.
        const float weight[4] = {1.f, 0.f, 2.f / 3.f, 1.f / 3.f};
        float aa = 0, bb = 0, ab = 0, ax[3] = {0, 0, 0}, bx[3] = {0, 0, 0};
        for (int i = 0; i < 16; ++i) {
            const float a = weight[index[i]], b = 1.f - a;
            aa += a * a; bb += b * b; ab += a * b;
            for (int k = 0; k < 3; ++k) {
                ax[k] += a * px[i][k];
                bx[k] += b * px[i][k];
            }
        }
        const float det = aa * bb - ab * ab;
        if (std::fabs(det) < 1e-6f) break;
        for (int k = 0; k < 3; ++k) {
            e0[k] = (ax[k] * bb - bx[k] * ab) / det;
            e1[k] = (bx[k] * aa - ax[k] * ab) / det;
        }
    }
    out[0] = uint8_t(c0 & 0xFF);
    out[1] = uint8_t(c0 >> 8);
    out[2] = uint8_t(c1 & 0xFF);
    out[3] = uint8_t(c1 >> 8);
    for (int b = 0; b < 4; ++b) out[4 + b] = uint8_t(bits >> (8 * b));
}

}  // namespace amr
