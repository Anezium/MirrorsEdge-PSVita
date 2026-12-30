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
enum class Family { Other, Scene, Lod, Level, Texture, Count };
inline Family family(const std::string& ext) {
    if (ext == ".vsc") return Family::Scene;
    if (ext == ".vsl") return Family::Lod;
    if (ext == ".vlp") return Family::Level;
    if (ext == ".vtex" || ext == ".vtx") return Family::Texture;
    return Family::Other;
}

struct Layout {
    struct Unit {
        uint64_t start;
        uint32_t size;
        Kind kind;
        Kind shuffle = Raw;
    };
    using Read = std::function<void(uint64_t, uint8_t*, size_t)>;
    uint64_t size, cursor = 0;
    Read read;
    std::vector<Unit> units;
    unsigned waveRows = 0;
    Family group = Family::Other;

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
    // Each span restarts the 64 KiB grid. All bytes between spans,
    // including padding and unknown fields, are also represented.
    void blocks(uint64_t n, Kind shuffle = Raw) {
        require(n <= size - cursor, "block range");
        while (n) {
            const auto part = n > blockSize ? blockSize : uint32_t(n);
            add(cursor, part, Raw);
            units.back().shuffle = shuffle;
            n -= part;
        }
    }
    struct Span {
        uint64_t at, bytes;
        Kind shuffle;
    };
    void spans(std::vector<Span>& ranges, bool exact) {
        std::sort(ranges.begin(), ranges.end(), [](const Span& a, const Span& b) { return a.at < b.at; });
        for (const auto& range : ranges) {
            require(range.at >= cursor && (!exact || range.at == cursor), "overlap or missing range");
            blocks(range.at - cursor);
            blocks(range.bytes, range.shuffle);
        }
    }
    void scene() {
        auto h = get(0, 96);
        auto field = [&](unsigned i) { return uint64_t(u32(&h[i * 4])); };
        const auto draws = field(5);
        require(field(14) == 96 && field(15) == 96 + 24 * field(3) &&
                    field(16) == field(15) + 2 * field(4) && field(17) == field(16) + 32 * draws &&
                    field(18) == field(17) + 24 * field(6) && field(22) == field(18) + 4 * field(7) &&
                    field(23) == field(22) + 56 * field(21) && field(23) + 4 <= field(19) &&
                    field(19) + field(20) == size && draws <= maxDirectory / (2 * refSize),
                "VSC1 v3 tables");
        const auto bindings = u32(get(field(23), 4).data());
        require(bindings <= 65535 && field(23) + 4 + 76ull * bindings == field(19), "VSC1 bindings");
        auto table = get(field(16), uint32_t(32 * draws));
        blocks(96);
        for (unsigned stream : {0u, 1u}) {
            const auto step = stream ? 2u : 24u;
            const auto total = field(3 + stream);
            std::vector<Span> ranges;
            for (size_t i = 0; i < draws; ++i) {
                auto* d = table.data() + 32 * i + (stream ? 0 : 8);
                const uint64_t start = u32(d), count = u32(d + 4);
                require(start + count <= total, "VSC1 draw bounds");
                if (count) ranges.push_back({field(14 + stream) + start * step, count * step, stream ? S2 : S24});
            }
            spans(ranges, true);
            require(cursor == field(15 + stream), "VSC1 incomplete draw coverage");
        }
        for (auto i : {17, 18, 22, 23, 19}) blocks(field(i) - cursor, S4);
        blocks(field(20));
    }
    void lod() {
        auto h = get(0, 56);
        uint64_t at = 56;
        auto levels = u32(&h[40]);
        require(levels <= 4096, "VSL2 levels");
        for (unsigned i = 0; i < levels; ++i) {
            auto n = u32(get(at, 4).data());
            require(n && n <= 1024, "VSL2 level name");
            at += 4 + n;
        }
        blocks(at);
        blocks(4ull * u32(&h[44]), S4);
        blocks(72ull * u32(&h[48]), S4);
        blocks(2ull * u32(&h[52]), S2);
        require(cursor == size, "VSL2 tables");
    }
    void level() {
        auto h = get(0, 48);
        auto levels = u32(&h[28]), images = u32(&h[32]), refs = u32(&h[36]);
        require(u32(&h[4]) == size && levels && levels <= 4096 && images <= 16384 && refs <= 262144,
                "VLP3 directory");
        auto rows = get(48, 176 * levels + 40 * images);
        const auto at = 48 + rows.size() + 4ull * refs;
        auto zones = u32(get(at, 4).data());
        require(zones && zones <= 256, "VLP3 sources");
        blocks(at + 4 + 32ull * zones, S4);
        std::vector<Span> ranges;
        auto span = [&](const uint8_t* s, Kind shuffle) {
            auto n = u32(s + 4);
            if (n) ranges.push_back({u32(s + 8), n, shuffle});
        };
        for (unsigned i = 0; i < levels; ++i) {
            auto* row = rows.data() + 176 * i;
            // Index is memory-only. Its byte count is not file storage.
            require(!(u32(row + 100) % 24) && !u32(row + 116) &&
                        u32(row + 124) == 5ull * u32(row + 144) + 72ull * u32(row + 148) + 2ull * u32(row + 152),
                    "VLP3 level spans");
            span(row + 96, S24);
            span(row + 120, S4);
            span(row + 132, S4);
        }
        for (unsigned i = 0; i < images; ++i) span(rows.data() + 176 * levels + 40 * i, S4);
        spans(ranges, false);
        blocks(size - cursor);
    }
    void texture() {
        auto h = get(0, 24);
        auto half = [](const uint8_t* p) { return unsigned(p[0]) | unsigned(p[1]) << 8; };
        auto mips = half(&h[12]), table = 24 + half(&h[14]);
        require(mips && mips <= 64 && h[6] && h[6] <= 8, "VTX1 header");
        auto rows = get(table, 16 * mips);
        blocks(table + rows.size());
        std::vector<Span> ranges;
        for (unsigned i = 0; i < mips; ++i) {
            const auto* row = rows.data() + 16 * i;
            require(u32(row + 4) && half(row + 8) && half(row + 10), "VTX1 mip");
            // RGB9E5 is an opaque 32-bit word, including its shared exponent.
            ranges.push_back({u32(row), u32(row + 4), h[6] == 8 ? S4 : Raw});
        }
        spans(ranges, false);
        blocks(size - cursor);
    }
    void graphics(Family type) {
        if (size < 8) return;
        auto h = get(0, 8);
        auto magic = [&](const char* id) { return !std::memcmp(h.data(), id, 4); };
        if (type == Family::Scene && magic("VSC1") && u32(&h[4]) == ((96u << 16) | 3)) scene();
        else if (type == Family::Lod && magic("VSL2") && u32(&h[4]) == 2) lod();
        else if (type == Family::Level && magic("VLP3")) level();
        else if (type == Family::Texture && magic("VTX1") && h[4] == 1 && !h[5]) texture();
        else return;
        group = type;
    }
    Layout(const std::string& ext, uint64_t bytes, Read reader, bool typed = true, bool splitVsc = true) : size(bytes), read(reader) {
        if (ext == ".amb")
            amb();
        else if (ext == ".alc")
            alc();
        else if (ext == ".vap")
            vap();
        else {
            if (typed && family(ext) != Family::Other) graphics(family(ext));
            // Validate every table and draw in both modes. Whole scenes use
            // the normal fixed grid, even alongside typed VSL/VTX files.
            if (group == Family::Scene && !splitVsc) {
                units.clear();
                cursor = 0;
            }
            blocks(size - cursor);
        }
        if (cursor < size) add(cursor, size - cursor, Metadata);
    }
};
} // namespace amr::mpk2
