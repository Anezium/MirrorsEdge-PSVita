// The rules of the widgets that hold a value: sliders and option buttons. No object here, so that a bench can run them.
#pragma once

#include <cstdint>

#include "core/ui/widget_image.h"

namespace amr::ui {

struct Range {  // UIRangeData
    float current = 0, low = 0, high = 0, nudge = 0;
    bool whole = false;
};
float range_value(const Range& r);                      // 0xC1EE90
double range_nudge(const Range& r);                     // 0xC1EE60: a hundredth of the range when it has none
bool range_set(Range& r, float value, bool clamp);      // 0xC214A0
bool slider_set(Range& r, float value, bool part);      // 0xC5C3B0. `part`: 0 to 1. True when the value moved
bool slider_step(Range& r, bool up);                    // the keys of 0xC849E0

struct SliderPlace {
    float edges[4] = {};  // left, top, right, bottom
    bool vertical = false;
    float bar = 0;                             // BarSize in pixels
    float marker_height = 0, marker_width = 0;  // MarkerHeight, MarkerWidth in pixels
};
float slider_marker(const SliderPlace& place, const Range& r);  // 0xC57160
// 0xC5C480: where the background, the bar and the marker go.
void slider_boxes(const SliderPlace& place, const Range& r, ImageBox& background, ImageBox& bar, ImageBox& marker);
ImageBox widget_box(const float* edges);  // 0xC5B4F0, 0xC5B630, 0xC5B350: the picture of a widget fills it

// 0x0126A7F0. The background of an option button ends at its left arrow. Its text is moved down by `down` and has
// `height` pixels.
struct OptionPlace {
    ImageBox background;
    float down = 0, height = 0;
};
OptionPlace option_place(const float* edges, float left_arrow);

// The choice of an option button among `count`.
bool option_has_previous(int index, int count, bool wrap);  // 0x0126C1F0
bool option_has_next(int index, int count, bool wrap);      // 0x0126C220
int option_previous(int index, int count, bool wrap);       // 0x0126C260, -1: no move
int option_next(int index, int count, bool wrap);           // 0x0126C2C0, -1: no move

float cosine_blend(float from, float to, float part);  // TdUtils.CosineInterp 0x011B3B80

}  // namespace amr::ui
