#pragma once
#include "mpk2.h"
#include "core/lz_block.h"
#include <algorithm>
#include <cstring>
#include <functional>
#include <set>
#include <stdexcept>

namespace amr::mpk2 {
using Bytes = std::vector<uint8_t>;
inline void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

inline uint64_t archiveBytes(uint64_t pos, uint64_t directoryBytes) {
    require(directoryBytes <= uint64_t(INT64_MAX) && pos <= uint64_t(INT64_MAX) - directoryBytes,
            "archive size overflow");
    return pos + directoryBytes;
}

// Reads only format metadata. The verifier applies the same boundaries to
// the reconstructed logical stream, including references to shared storage.
struct Layout {
    struct Unit {
        uint64_t start;
        uint32_t size;
        Kind kind;
    };
    using Read = std::function<void(uint64_t, uint8_t*, size_t)>;
    uint64_t size, cursor = 0;
    Read read;
    std::vector<Unit> units;
    unsigned waveRows = 0;

    Bytes get(uint64_t off, uint32_t n) const {
        require(off <= size && n <= size - off, "short input metadata");
        Bytes b(n);
        read(off, b.data(), n);
        return b;
    }
    void add(uint64_t at, uint64_t n, Kind kind) {
        require(n && n <= UINT32_MAX && at >= cursor && at <= size && n <= size - at,
                "overlap or invalid unit range");
        if (at > cursor) add(cursor, at - cursor, Metadata);
        require(units.size() < maxDirectory / refSize, "too many units");
        units.push_back({at, uint32_t(n), kind});
        cursor = at + n;
    }
    void amb() {
        auto h = get(0, 236);
        uint32_t count = u32(&h[148]), start = u32(&h[152]);
        require(!std::memcmp(h.data(), "AMB1", 4) && u32(&h[4]) == 3 && u32(&h[144]) == 3 && count &&
                    count <= 3 * 1024 && start == 236 + 12 * count && u32(&h[156]) == size,
                "AMB1 v3 header");
        auto table = get(236, count * 12);
        const auto expected = u32(&h[172]);
        put32(&h[172], 0);
        require(crc32(table.data(), table.size(), crc32(h.data(), h.size())) == expected, "AMB1 header CRC");
        uint64_t at = start;
        uint32_t block = 0;
        for (unsigned section = 0; section < 3; ++section) {
            const auto* desc = h.data() + 176 + section * 20;
            const auto rawBytes = u32(desc), blocks = u32(desc + 4);
            require(rawBytes <= (64u << 20) && blocks == (rawBytes + blockSize - 1) / blockSize &&
                        blocks <= count - block && u32(desc + 12) == block && u32(desc + 16) == at,
                    "AMB1 section");
            uint64_t rawTotal = 0, begin = at;
            for (unsigned i = 0; i < blocks; ++i, ++block) {
                auto* p = &table[block * 12];
                uint32_t raw = u32(p), stored = u32(p + 4);
                require(stored && stored <= raw && raw <= blockSize, "AMB1 sizes");
                add(at, stored, Amb);
                at += stored;
                rawTotal += raw;
            }
            require(rawTotal == rawBytes && at - begin == u32(desc + 8), "AMB1 section totals");
        }
        require(at == size && block == count, "AMB1 coverage");
    }
    void alc() {
        auto h = get(0, 160);
        const uint64_t keyBytes = u32(&h[12]), count = u32(&h[136]);
        require(!std::memcmp(h.data(), "ALC3", 4) && u32(&h[4]) == 7 && u32(&h[8]) == size && keyBytes &&
                    !(keyBytes % 8) && count <= (1u << 20),
                "ALC3 v7 header");
        auto lead = get(160 + keyBytes, 8);
        const uint64_t front = u32(lead.data()), shared = u32(&lead[4]);
        const uint64_t rows = 168 + keyBytes;
        uint64_t small =
            (rows + 40 * count + 8 * shared + 132ull * u32(&h[148]) + 28ull * u32(&h[152]) + 3ull * u32(&h[20]) + 3) &
            ~uint64_t(3);
        const uint64_t groups = 20ull * u32(&h[24]);
        require(shared <= count && small + groups <= front && front <= size && !(front % 4), "ALC3 front");
        uint64_t large = front, vertices = 0, nodes = 0, triangles = 0, big = 0;
        // Two physical runs, each in descriptor order. Never share the
        // instance array, rank table, solids or checksums as mesh geometry.
        std::vector<Unit> tail;
        for (uint32_t i = 0; i < count; ++i) {
            auto row = get(rows + 40ull * i, 40);
            uint64_t v = u32(&row[20]), t = u32(&row[28]), n = u32(&row[36]);
            require(v && t && n && v <= 65536 && t <= 65536 && u32(&row[16]) == vertices &&
                        u32(&row[24]) == triangles && u32(&row[32]) == nodes,
                    "ALC3 mesh indices");
            vertices += v;
            triangles += t;
            nodes += n;
            uint64_t bytes = (12 * v + 28 * n + 10 * t + 3) & ~uint64_t(3);
            if (bytes < 4096) {
                require(bytes <= front - small - groups, "ALC3 small mesh");
                add(small, bytes, Mesh);
                small += bytes;
            } else {
                require(bytes <= size - large, "ALC3 shared mesh");
                tail.push_back({large, uint32_t(bytes), Mesh});
                large += bytes;
                ++big;
            }
        }
        require(large == size && shared == big && vertices == u32(&h[16]) && triangles == u32(&h[140]) &&
                    nodes == u32(&h[144]),
                "ALC3 mesh totals");
        for (auto u : tail) add(u.start, u.size, u.kind);
    }
    void vap() {
        auto h = get(0, 20);
        uint32_t packed = u32(&h[4]), payload = u32(&h[8]), raw = u32(&h[16]);
        require(!std::memcmp(h.data(), "VAP1", 4) && packed && packed <= (4u << 20) && raw >= 8 &&
                    raw <= (4u << 20) && payload <= INT32_MAX && 20ull + packed + payload == size,
                "VAP1 header");
        auto encoded = get(20, packed);
        Bytes index(raw);
        require(lz4_block_decode(encoded.data(), packed, index.data(), raw) &&
                    crc32(index.data(), raw) == u32(&h[12]),
                "VAP1 index CRC or LZ4");
        size_t pos = 0;
        auto take = [&](size_t n) {
            require(n <= raw - pos, "VAP1 short record");
            pos += n;
            return index.data() + pos - n;
        };
        waveRows = u32(take(4));
        unsigned cues = u32(take(4));
        require(waveRows && waveRows <= 32768 && cues <= 32768, "VAP1 counts");
        std::set<std::pair<uint32_t, uint32_t>> ranges;
        for (unsigned i = 0; i < waveRows + cues; ++i) {
            auto len = u32(take(4));
            require(len && len <= 1024, "VAP1 key");
            take(len);
            if (i < waveRows) {
                auto p = take(40);
                uint32_t at = u32(p), n = u32(p + 4), channels = u32(p + 16) & 255, frames = u32(p + 20);
                require(at <= payload && n && n <= payload - at && n <= (32u << 20) && channels && channels <= 2 &&
                            frames && frames <= 33554432 && n == ((frames + 511) / 512) * channels * 260,
                        "VAP1 IMA range");
                ranges.emplace(at, n);
            } else {
                uint32_t count = u32(take(4));
                require(count <= waveRows, "VAP1 cue count");
                while (count--) require(u32(take(4)) < waveRows, "VAP1 cue reference");
            }
        }
        require(pos == raw, "VAP1 trailing index");
        for (auto [off, n] : ranges) add(20ull + packed + off, n, Wave);
    }
    Layout(const std::string& ext, uint64_t bytes, Read reader) : size(bytes), read(reader) {
        if (ext == ".amb")
            amb();
        else if (ext == ".alc")
            alc();
        else if (ext == ".vap")
            vap();
        else
            while (cursor < size) add(cursor, size - cursor > blockSize ? blockSize : size - cursor, Raw);
        if (cursor < size) add(cursor, size - cursor, Metadata);
    }
};
} // namespace amr::mpk2
