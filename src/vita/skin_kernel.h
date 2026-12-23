// One cache line per vertex, one store per output vertex. The arithmetic, its
// order and its rounding are those of me_skin::skin_split_range: this file only
// changes where the inputs live and how many instructions carry them.
#pragma once

#include <cstring>

#include "vita/alice_file.h"

namespace amr::vita {

// One bone as the kernel reads it: the skin matrix, then its rotation in the
// draw stream's 0..255 units (alice_normal_palette), one column per vector.
struct alignas(32) SkinBone {
    float position[4][4];
    float normal[3][4];
    float pad[4];
};
static_assert(sizeof(SkinBone) == 128, "four cache lines per bone");

struct SkinPalette {
    std::vector<SkinBone> bones;
    // No bone can shorten a unit bind normal below the vertex program's 0.5
    // guard. A vertex that follows one bone then never needs the test.
    bool regular = false;

    template <class Matrix>
    void build(size_t count, Matrix matrix) {
        bones.resize(count);
        for (size_t i = 0; i < count; ++i) {
            const Mat4 m = matrix(i);
            std::memcpy(bones[i].position, m.m, sizeof m.m);
        }
        finish();
    }
    void build(const std::vector<Mat4>& palette) {
        build(palette.size(), [&](size_t i) -> const Mat4& { return palette[i]; });
    }

private:
    void finish();
};

// Skin [begin, end) into write-only memory. Every byte of each vertex is
// written: the reserved byte and the second UV, which no program reads, as zero.
void skin_lines_range(const AliceMesh& mesh, const SkinPalette& palette, AliceDrawVertex* out,
                      size_t begin, size_t end);

}  // namespace amr::vita
