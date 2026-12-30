#pragma once
#include <stdint.h>
#include <string_view>

// MPK2 v2. Byte offsets, never native structs. See docs/MPK2.md.
namespace amr::mpk2 {
constexpr uint32_t version = 2, alignment = 16, blockSize = 65536;
constexpr uint32_t headerSize = 64, fileSize = 304, refSize = 16, extentSize = 32;
constexpr uint32_t maxDirectory = 64u << 20, pathSize = 256;
enum Partition : uint32_t { Common, Chapter, Language };
// Header +56 is a little-endian feature mask. Zero retains the original
// fixed-block layout. Old readers reject any feature before reading data.
constexpr uint64_t typedBlocks = 1, coldFrames = 2;
enum Kind : uint32_t { Raw, Lz4, Metadata, Amb, Mesh, Wave, S2, S4, S24, Zstd, KindCount };
inline bool featuresValid(uint64_t mask, uint32_t partition) {
    return partition <= Language && !(mask & ~(typedBlocks | coldFrames)) &&
           (!(mask & coldFrames) || partition == Common);
}
inline bool coldPath(std::string_view key) {
    const auto dot = key.rfind('.');
    if (dot == key.npos) return false;
    const auto ext = key.substr(dot);
    return ext == ".meup" || ext == ".vst" || ext == ".ini";
}
inline unsigned stride(uint32_t kind) {
    return kind == S2 ? 2 : kind == S4 ? 4 : kind == S24 ? 24 : 0;
}
inline bool compressed(uint32_t kind) { return kind == Lz4 || kind >= S2; }
inline bool validCodec(uint64_t features, uint32_t kind, uint32_t raw, uint32_t stored) {
    if (kind >= KindCount || !raw || !stored || (kind == Wave && raw > (32u << 20))) return false;
    if (kind >= Metadata && kind <= Wave) return raw == stored;
    if (raw > blockSize) return false;
    if (kind == Raw) return raw == stored;
    if (kind == Zstd && !(features & coldFrames)) return false;
    if (stride(kind) && !(features & typedBlocks)) return false;
    return 100ull * stored < 96ull * raw;
}
namespace header {
constexpr unsigned magic = 0, revision = 4, files = 8, refs = 12, extents = 16, partition = 20, directory = 24,
                   bytes = 32, logical = 40, indexCrc = 48, crc = 52, reserved = 56;
}
namespace file {
constexpr unsigned path = 0, bytes = 256, first = 264, count = 268, sha = 272;
}
namespace ref {
constexpr unsigned start = 0, id = 8, bytes = 12;
}
namespace extent {
constexpr unsigned offset = 0, bytes = 8, stored = 12, crc = 16, kind = 20, reserved = 24;
}
inline uint32_t u32(const uint8_t* p) {
    return p[0] | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
}
inline uint64_t u64(const uint8_t* p) { return u32(p) | uint64_t(u32(p + 4)) << 32; }
inline void put32(uint8_t* p, uint32_t n) {
    for (unsigned i = 0; i < 4; ++i) p[i] = uint8_t(n >> (8 * i));
}
inline void put64(uint8_t* p, uint64_t n) {
    put32(p, uint32_t(n));
    put32(p + 4, uint32_t(n >> 32));
}
inline uint64_t indexBytes(uint32_t files, uint32_t refs, uint32_t extents) {
    return uint64_t(files) * fileSize + uint64_t(refs) * refSize + uint64_t(extents) * extentSize;
}
} // namespace amr::mpk2
