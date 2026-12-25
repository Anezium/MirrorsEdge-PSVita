// What the renderer of the console draws for the interface: the rectangles of `DrawList`, put together by picture.
// Nothing here knows the GPU, so the host tests it and counts the draws.
#pragma once

#include <cstdint>
#include <vector>

namespace amr {
struct Object;
}
namespace amr::ui {

struct DrawList;

struct UiVertex {
    float x, y, u, v;
    uint8_t color[4];  // as the frame holds it: the renderer multiplies it with the texel and writes it
};
static_assert(sizeof(UiVertex) == 20, "the vertex format of the renderer");

struct UiBatch {
    const Object* texture = nullptr;  // null: plain colour
    int32_t column = -1;              // in DrawList.columns: drawn with the program of the columns
    uint8_t blend = 0;
    bool opacity = false;             // as in Quad
    uint32_t first = 0, quads = 0;    // four vertices each
};

struct UiBatches {
    std::vector<UiBatch> batches;
    std::vector<UiVertex> vertices;

    // Rectangles outside of the view or without opacity are left out. A rectangle joins an earlier batch only when
    // nothing drawn in between lies on it, so the picture stays the one of the list.
    void build(const DrawList& list, float width, float height);

private:
    struct Box { float left, top, right, bottom; };
    struct Entry { uint32_t quad, batch; };
    std::vector<Box> boxes_, around_;  // of each rectangle that is kept, and of each batch
    std::vector<Entry> kept_;
    std::vector<uint32_t> next_;
};

}  // namespace amr::ui
