// What a hit does to the finished scene: the blur of the lens, then the full-screen materials of the wound, the blow, the
// fall and the flash. Each of them only takes a part of the light of a pixel away, a part that changes slowly over the
// screen: a coarse grid of vertices holds it, and the colour table of the last pass has it as its second side. The
// contrast of a wound is in it too, so it can be a little above 1. No GXM here: the host tools use the same numbers.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>

#include "core/me_fade.h"
#include "vita/added_light.h"
#include "vita/lightmap_math.h"
#include "vita/post_lut.h"

namespace amr { namespace vita {
// The materials of Startup_INT, M_FX_FullScreenFX_*, on the light of the scene before the exposure. u and v go from 0 at
// the top left to 1.
struct HitMaterials {
    static constexpr float pivot = .05f;  // the grey that the contrast of a wound does not move
    // Health: how much of the picture is left toward its border, 1 in the middle.
    static float clear(float health, float u, float v) {
        const float x = 1.4f * u - .7f, y = 1.4f * v - .7f;
        return std::pow(std::max(0.f, 1 - (x * x + y * y)), std::clamp((1 - health) * 1.5f, 0.f, 5.f));
    }
    static float contrast(float health) { return 1 + (1 - health) * .25f; }
    static float grey(float health) { return std::clamp(1 - health, 0.f, .85f); }

    // The part of the light that stays, for each channel. The square of the scene in the dark border of a light wound is
    // left out: at most .02 of the light.
    static void left(const MeHitPicture& hit, float u, float v, float out[3]) {
        out[0] = out[1] = out[2] = 1;
        if (hit.health < 1) {
            const float all = clear(hit.health, u, v), red = hit.beat * (1 - all);
            for (int k = 0; k < 3; ++k) out[k] = all;
            if (hit.health <= .4f) out[0] += (1 - all) * red * red;
        }
        if (hit.melee > 0) {
            const float turn = 6.28318531f * hit.melee_side;
            const float x = .5f * (.9f * u - .5f * std::sin(turn) - .5f), y = .5f * (.9f * v + .5f * std::cos(turn) - .5f);
            const float t = std::pow((1 - std::sqrt(x * x + y * y)) * std::clamp(3 * hit.melee, 0.f, .95f), .75f);
            out[1] *= 1 - t * t, out[2] *= 1 - t * t;
        }
        if (hit.fall > 0) {
            const float k = std::clamp(5 * hit.fall, 0.f, 1.f);
            const float up = .2f + .8f * std::pow(hit.fall, 1.5f) + .6f * v;
            const float other = std::max(0.f, 1 - k + .3f * k * (1 - 5 * std::clamp(k * up * up, 0.f, 1.f)));
            out[0] *= 1 - .7f * k, out[1] *= other, out[2] *= other;
        }
    }
    static float flash(float amount) { return (1 + amount) * (99 * amount + 1); }

    // One pixel as the PC draws it, for the host. The lens and the taser are not in it.
    static void apply(const MeHitPicture& hit, float u, float v, float rgb[3]) {
        if (hit.health < 1) {
            const float all = clear(hit.health, u, v), much = contrast(hit.health), pale = grey(hit.health);
            float x[3], border[3];
            for (int k = 0; k < 3; ++k) {
                x[k] = (rgb[k] - pivot) * much + pivot;
                border[k] = hit.health > .4f ? .15f * rgb[k] : k ? 0 : hit.beat * (1 - all);
            }
            const float light = x[0] * .3f + x[1] * .59f + x[2] * .11f;
            for (int k = 0; k < 3; ++k)
                rgb[k] = std::clamp((border[k] * border[k] * (1 - all) + all) * (x[k] + (light - x[k]) * pale), 0.f, 35.f);
        }
        MeHitPicture other = hit;
        other.health = 1;
        float part[3];
        left(other, u, v, part);
        for (int k = 0; k < 3; ++k) {
            rgb[k] *= part[k];
            if (hit.fall > 0) rgb[k] = std::min(rgb[k], 1.f);
            if (hit.flash > 0) rgb[k] = std::min(rgb[k] * flash(hit.flash), 1.f);
        }
    }
};

// The screen as a grid. A corner holds the row of the table for what stays of the light, in quarters of a row.
struct HitGrid {
    static constexpr int columns = 16, rows = 8, points = (columns + 1) * (rows + 1), corners = columns * rows * 6;
    struct Vertex { float x, y; uint8_t row[4]; };
    static constexpr int whole = 56, last = 63;  // the rows for all of the light and for the most, 1.27 times it

    static void indices(uint16_t* out) {
        for (int y = 0; y < rows; ++y) for (int x = 0; x < columns; ++x) {
            const int a = y * (columns + 1) + x, b = a + columns + 1;
            for (int i : {a, b, b + 1, a, b + 1, a + 1}) *out++ = uint16_t(i);
        }
    }
    // `death`: MeScreenFade::death_terms, or null. Its part that follows the depth is the work of the shader.
    static void fill(const MeHitPicture& hit, const float* death, Vertex* out) {
        for (int y = 0; y <= rows; ++y) for (int x = 0; x <= columns; ++x) {
            const float u = float(x) / columns, v = float(y) / rows;
            float part[3];
            HitMaterials::left(hit, u, v, part);
            const float more = hit.health < 1 ? HitMaterials::contrast(hit.health) : 1;
            const float a = u - .5f, b = (v - .5f) * 1.5f, dead = death ? std::max(0.f, death[1] - death[2] * (a * a + b * b)) : 1;
            Vertex to{u * 2 - 1, 1 - v * 2, {}};
            for (int k = 0; k < 3; ++k) to.row[k] = uint8_t(std::min(float(last), std::sqrt(part[k] * dead * more) * whole) * 4 + .5f);
            to.row[3] = 0;
            *out++ = to;
        }
    }
};

// What the last pass does to the stored colour before the table: scale, offset and limit of each channel, and what the
// grey of the picture adds to all three. These two act on the curve of the scene, not on its light: near enough, and it
// costs two instructions.
struct HitMix {
    float mix[3], grey[3];

    // `gain`: from linear light to the stored scene.
    HitMix(const MeHitPicture& hit, float gain) {
        float scale = 1, offset = 0;
        if (hit.health < 1) {
            // The contrast is a factor, which the grid has, and a part to take away before it. That one is the line through
            // the true result for a dark and for a bright pixel.
            const float much = HitMaterials::contrast(hit.health), fixed = HitMaterials::pivot * gain * (1 / much - 1);
            const auto real = [&](float stored) {
                return xbox_linear_to_gamma_fast(std::max(0.f, xbox_gamma_to_linear_fast(stored) + fixed));
            };
            constexpr float dark = .2f, bright = .7f;
            scale = (real(bright) - real(dark)) / (bright - dark);
            offset = real(dark) - scale * dark;
        }
        if (hit.flash > 0) {
            const float more = 1 / xbox_linear_to_gamma_fast(1 / HitMaterials::flash(hit.flash));
            scale *= more, offset *= more;
        }
        const bool capped = hit.flash > 0 || hit.fall > 0;
        const float pale = hit.health < 1 ? HitMaterials::grey(hit.health) : 0;
        // The middle of the first and of the last column of the table.
        constexpr float side = float(LightTable::columns - 1) / LightTable::columns, half = .5f / LightTable::columns;
        mix[0] = scale * (1 - pale) * side;
        mix[1] = offset * side + half;
        mix[2] = (capped ? std::min(1.f, xbox_linear_to_gamma_fast(gain)) : 1.f) * side + half;
        const float weight[3] = {.3f, .59f, .11f};
        for (int k = 0; k < 3; ++k) grey[k] = weight[k] * pale * scale * side;
    }
};

// The lens: DOFAndBloomEffect of FX_PostProcess. What is far from the distance of the focus gets blurred, with the blur of
// the glare (GlareTerms). A small picture holds the blurred scene times its share, and the share.
struct LensTerms {
    static constexpr float sharp = 400, power = 2;  // FocusInnerRadius and FalloffExponent of the class DOFEffect
    float depth[4]{};   // far / (far - near), the same times near, the focus, one over the range that stays sharp
    float amount[4]{};  // one pixel of the scene, the most of the blur before and behind the focus

    LensTerms() = default;
    LensTerms(const MeHitPicture& hit, float znear, float zfar, int width = 960, int height = 544) {
        depth[0] = zfar / (zfar - znear), depth[1] = depth[0] * znear;
        depth[2] = hit.focus, depth[3] = 1 / sharp;
        amount[0] = 1.f / width, amount[1] = 1.f / height;
        amount[2] = hit.near_blur, amount[3] = hit.blur;
    }
    static float share(const MeHitPicture& hit, float along) {
        const float off = std::min(1.f, std::fabs(along - hit.focus) / sharp);
        return std::min(along > hit.focus ? hit.blur : hit.near_blur, off * off);
    }
};

// The colour table with the part of the light that stays as its second side, a square root.
class HitTable {
public:
    static constexpr int columns = LightTable::columns, rows = LightTable::rows;
    static constexpr size_t bytes = LightTable::bytes;
    static_assert(rows == HitGrid::last + 1);
    static constexpr float row_scale = 255.f / 4 / rows;  // from a corner of the grid, as a byte of 0 to 1, to the texture

    HitTable() : place_(std::make_unique<std::array<uint16_t, size_t(columns) * rows>>()) {
        for (int y = 0; y < rows; ++y) for (int x = 0; x < columns; ++x) {
            const float root = float(y) / HitGrid::whole, stored = float(x) / (columns - 1);
            const float light = xbox_gamma_to_linear_fast(stored) * root * root;
            // All of it left: the same place, whatever the two curves do.
            const float place = y == HitGrid::whole ? stored : std::clamp(xbox_linear_to_gamma_fast(light), 0.f, 1.f);
            (*place_)[size_t(y) * columns + x] = uint16_t(place * (PostLut::size - 1) + .5f);
        }
    }
    void build(const PostLut& lut, uint32_t* out) const { LightTable::colours(lut, place_->data(), place_->size(), out); }

private:
    std::unique_ptr<std::array<uint16_t, size_t(columns) * rows>> place_;
};
}}  // namespace amr::vita
