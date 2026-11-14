// GXM swizzled-layout tests: the console rejects linear DXT textures, so the
// Vita uploader uses sceGxmTextureInitSwizzled. These tests cover the block
// (Morton/transposed) order without any game data.
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "core/gxm_swizzle.h"
#include "test.h"

using namespace amr;

TEST(gxm_swizzle_known_4x4) {
    const uint32_t want[16][2] = {
        {0, 0}, {0, 1}, {1, 0}, {1, 1}, {0, 2}, {0, 3}, {1, 2}, {1, 3},
        {2, 0}, {2, 1}, {3, 0}, {3, 1}, {2, 2}, {2, 3}, {3, 2}, {3, 3},
    };
    for (uint32_t i = 0; i < 16; ++i) {
        uint32_t x = 99, y = 99;
        CHECK(gxm_swizzle_element(i, 4, 4, &x, &y));
        CHECK_EQ(x, want[i][0]);
        CHECK_EQ(y, want[i][1]);
    }
}

TEST(gxm_swizzle_is_a_permutation) {
    for (uint32_t h = 1; h <= 32; h *= 2) {
        for (uint32_t w = 1; w <= 32; w *= 2) {
            std::vector<uint8_t> seen(size_t(w) * h, 0);
            for (uint32_t i = 0; i < w * h; ++i) {
                uint32_t x = 0, y = 0;
                CHECK(gxm_swizzle_element(i, w, h, &x, &y));
                CHECK(x < w && y < h);
                const size_t at = size_t(y) * w + x;
                CHECK_EQ(int(seen[at]), 0);
                seen[at] = 1;
            }
            for (uint8_t s : seen) CHECK_EQ(int(s), 1);
        }
    }
}

TEST(gxm_swizzle_8x4_rectangular) {
    uint32_t x = 0, y = 0;
    CHECK(gxm_swizzle_element(0, 8, 4, &x, &y));
    CHECK_EQ(x, 0u);
    CHECK_EQ(y, 0u);
    CHECK(gxm_swizzle_element(1, 8, 4, &x, &y));
    CHECK_EQ(x, 0u);
    CHECK_EQ(y, 1u);
    // Second 4x4 tile starts at memory element 16 -> logical x 4..7.
    CHECK(gxm_swizzle_element(16, 8, 4, &x, &y));
    CHECK_EQ(x, 4u);
    CHECK_EQ(y, 0u);
}

TEST(gxm_swizzle_mip_round_trip) {
    constexpr uint32_t w = 8, h = 4, element = 8;
    std::vector<uint8_t> linear(size_t(w) * h * element);
    for (size_t i = 0; i < size_t(w) * h; ++i)
        for (uint32_t k = 0; k < element; ++k) linear[i * element + k] = uint8_t(i + k * 17);
    std::vector<uint8_t> swizzled;
    std::string error;
    CHECK(gxm_swizzle_mip(linear.data(), linear.size(), w, h, element, &swizzled, &error));
    CHECK_EQ(swizzled.size(), linear.size());
    for (uint32_t i = 0; i < w * h; ++i) {
        uint32_t x = 0, y = 0;
        CHECK(gxm_swizzle_element(i, w, h, &x, &y));
        const size_t from = (size_t(y) * w + x) * element;
        CHECK(std::memcmp(&swizzled[size_t(i) * element], &linear[from], element) == 0);
    }
}

TEST(gxm_swizzle_mip_rejects_bad_sizes) {
    std::vector<uint8_t> out;
    std::string error;
    const uint8_t byte = 0;
    CHECK(!gxm_swizzle_mip(&byte, 1, 3, 4, 1, &out, &error));
    CHECK(!gxm_swizzle_mip(&byte, 1, 4, 4, 2, &out, &error));
    CHECK(!gxm_swizzle_mip(&byte, 0, 0, 4, 1, &out, &error));
    CHECK(!gxm_swizzle_mip(nullptr, 16, 4, 4, 1, &out, &error));
}

TEST(gxm_swizzle_512x128_dxt_blocks) {
    // A 512x128 DXT1 texture is 128x32 blocks; the layout must still be a
    // permutation and keep every 8-byte block intact.
    constexpr uint32_t w = 128, h = 32, element = 8;
    std::vector<uint8_t> linear(size_t(w) * h * element);
    for (size_t i = 0; i < size_t(w) * h; ++i)
        for (uint32_t k = 0; k < element; ++k) linear[i * element + k] = uint8_t(i * 3 + k);
    std::vector<uint8_t> swizzled;
    std::string error;
    CHECK(gxm_swizzle_mip(linear.data(), linear.size(), w, h, element, &swizzled, &error));
    for (uint32_t i = 0; i < w * h; ++i) {
        uint32_t x = 0, y = 0;
        CHECK(gxm_swizzle_element(i, w, h, &x, &y));
        const size_t from = (size_t(y) * w + x) * element;
        CHECK(std::memcmp(&swizzled[size_t(i) * element], &linear[from], element) == 0);
    }
}
