#include "core/ui/widget_column.h"

#include <algorithm>

namespace amr::ui {
namespace {
float clamp01(float v) { return std::clamp(v, 0.f, 1.f); }
constexpr float kAcross = 40.f, kDown = .15f, kEdge = 20.f, kSharp = 512.f, kSide = 5.f;
}  // namespace

ColumnFrame column_frame(const Column& c, float seconds) {
    ColumnFrame f;
    const float width = c.width * .9f;
    f.timeline = c.movement_offset * kSide + seconds * .015f;
    f.amount = c.movement;
    f.right_edge = width * kEdge + kEdge;
    f.left_edge = (1.f - width) * kEdge - 1.f;
    f.right_down = (c.right * kSide + seconds) * kDown;
    f.left_down = (c.left * kSide + seconds) * -kDown;
    f.top = c.select_top * kSharp;
    f.bottom = c.select_bottom * kSharp;
    f.rest = 1.f - c.select_opacity;
    std::copy_n(c.select, 3, f.select);
    std::copy_n(c.stick, 3, f.stick);
    return f;
}

float column_move(const ColumnFrame& f, float timeline) { return (timeline - .5f) * f.amount * 5.f; }

void column_masks(const ColumnFrame& f, float move, float u, float v, float* left, float* right) {
    left[0] = u * kAcross - (f.left_edge + move);
    left[1] = v * kDown + f.left_down;
    right[0] = u * kAcross - (f.right_edge + move);
    right[1] = v * kDown + f.right_down;
}

void column_pixel(const ColumnFrame& f, float v, float left, float right, float shadow, float* out) {
    static const float dark[3] = {.1f, .2f, .4f};  // of the shadow
    const float outside = clamp01(clamp01(f.top - v * kSharp) + clamp01(v * kSharp - f.bottom) + f.rest);
    for (int i = 0; i < 3; ++i) {
        const float face = f.select[i] + outside * (f.stick[i] - f.select[i]);
        out[i] = dark[i] + right * (face - dark[i]);
    }
    out[3] = left * clamp01(right + shadow);
}

}  // namespace amr::ui
