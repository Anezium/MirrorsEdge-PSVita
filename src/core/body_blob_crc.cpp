#include "body_blob.h"

namespace amr {
namespace {
// Slicing-by-8 tables: the same CRC-32 as zlib, about three times the byte-at-
// a-time loop on the A9 and no pass over the payload beyond the one the decode
// already makes.

struct CrcTable {
    uint32_t rows[8][256] = {};
    constexpr CrcTable() {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            rows[0][i] = c;
        }
        for (int t = 1; t < 8; ++t)
            for (uint32_t i = 0; i < 256; ++i) {
                const uint32_t prev = rows[t - 1][i];
                rows[t][i] = rows[0][prev & 0xFF] ^ (prev >> 8);
            }
    }
};
constexpr CrcTable kCrcTable;

} // namespace

uint32_t body_blob_crc32(const void* data, size_t n, uint32_t seed) {
    const uint8_t* p = static_cast<const uint8_t*>(data);
    uint32_t crc = ~seed;
    while (n >= 8) {
        const uint32_t one = crc ^ (uint32_t(p[0]) | uint32_t(p[1]) << 8 |
                                    uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24);
        const uint32_t two = uint32_t(p[4]) | uint32_t(p[5]) << 8 | uint32_t(p[6]) << 16 |
                             uint32_t(p[7]) << 24;
        crc = kCrcTable.rows[7][one & 0xFF] ^ kCrcTable.rows[6][(one >> 8) & 0xFF] ^
              kCrcTable.rows[5][(one >> 16) & 0xFF] ^ kCrcTable.rows[4][one >> 24] ^
              kCrcTable.rows[3][two & 0xFF] ^ kCrcTable.rows[2][(two >> 8) & 0xFF] ^
              kCrcTable.rows[1][(two >> 16) & 0xFF] ^ kCrcTable.rows[0][two >> 24];
        p += 8;
        n -= 8;
    }
    while (n--) crc = kCrcTable.rows[0][(crc ^ *p++) & 0xFF] ^ (crc >> 8);
    return ~crc;
}

} // namespace amr
