#include "mpk2_vfs.h"
#include "read_witness.h"
#include "mpk2_format.h"
#include "body_blob.h"
#include "mpk2_vfs_codec.h"
#include <algorithm>
#include <atomic>
#include <cstring>

namespace amr::vfs {
namespace {
using namespace mpk2;
constexpr uint32_t pageSize = 16384, pageCount = 96, maxReaders = 8, window = 32;
constexpr size_t gatherSize = 2 * blockSize;
static_assert(pageSize % alignment == 0 && refSize == alignment && extentSize < fileSize &&
              fileSize < pageSize);
#ifdef AMR_TEST_SWITCHES
std::atomic<uint64_t> reads{0}, logical{0}, hits{0}, misses{0};
#define COUNT(name) name.fetch_add(1, std::memory_order_relaxed)
#else
#define COUNT(name) ((void)0)
#endif

struct Range {
    uint64_t pos;
    uint8_t* dst;
    uint32_t size;
};

bool payload(const Source& source, uint64_t at, uint8_t* dst, size_t n) {
    COUNT(reads);
    return source.read(at, dst, n);
}

struct Workspace {
    std::mutex lock;
    Range queue[window];
    uint8_t buffer[gatherSize];
    uint64_t owner = 0, decodedAt = 0;

    const uint8_t* cached = nullptr;

    // Invalidate before any write, even if a read or a decode fails.
    const uint8_t* decode(BlockDecoder& decoder, const Source& source, uint64_t archive, uint64_t pos, uint32_t stored, uint32_t raw,
                          uint32_t crc, uint32_t kind) {
        if (owner == archive && decodedAt == pos) return cached;
        owner = 0;
        if (!payload(source, pos, buffer, stored) || body_blob_crc32(buffer, stored) != crc) return nullptr;
        cached = decoder.decode(kind, buffer, stored, buffer + blockSize, raw);
        if (!cached) return nullptr;
        owner = archive;
        decodedAt = pos;
        return cached;
    }

    bool gather(const Source& source, unsigned count) {
        std::sort(queue, queue + count, [](const Range& a, const Range& b) { return a.pos < b.pos; });
        for (unsigned i = 0; i < count;) {
            const auto& first = queue[i];
            uint64_t end = first.pos + first.size;
            unsigned j = i + 1;
            // Accept duplicates, exact adjacency and at most one alignment gap.
            while (end - first.pos <= gatherSize && j < count && queue[j].pos < end + alignment) {
                const auto next = queue[j].pos + queue[j].size;
                if (next - first.pos > gatherSize) break;
                if (next > end) end = next;
                ++j;
            }
            if (j == i + 1) {
                if (!payload(source, first.pos, first.dst, first.size)) return false;
            } else {
                owner = 0;
                if (!payload(source, first.pos, buffer, size_t(end - first.pos))) return false;
                for (unsigned k = i; k < j; ++k)
                    std::memcpy(queue[k].dst, buffer + size_t(queue[k].pos - first.pos), queue[k].size);
            }
            // Attribute each scattered span to its own logical destination.
            ME_WITNESS(for (unsigned k = i; k < j; ++k)
                           witness::packed_bytes(queue[k].dst, 0, queue[k].size, queue[k].pos, queue[k].size));
            i = j;
        }
        return true;
    }
};

// Serial mount scan, independent of all page and payload locks. Each index
// byte enters the CRC exactly once, including split records on the last page.
struct Scan {
    std::mutex lock;
    uint8_t buffer[pageSize];
    uint32_t crc, cursor, valid;
    uint64_t at, end;
    void start(uint64_t begin, uint64_t limit) {
        crc = cursor = valid = 0;
        at = begin;
        end = limit;
    }
    bool next(const Source& source, uint8_t* dst, uint32_t n) {
        while (n) {
            if (cursor == valid) {
                valid = end - at < pageSize ? uint32_t(end - at) : pageSize;
                if (!valid || !source.read(at, buffer, valid)) return false;
                crc = body_blob_crc32(buffer, valid, crc);
                at += valid;
                cursor = 0;
            }
            const auto take = n < valid - cursor ? n : valid - cursor;
            std::memcpy(dst, buffer + cursor, take);
            cursor += take;
            dst += take;
            n -= take;
        }
        return true;
    }
};

bool component(std::string_view part) {
    if (part.empty() || part.back() == '.' || part.back() == ' ') return false;
    auto stem = part.substr(0, part.find('.'));
    while (!stem.empty() && stem.back() == ' ')
        stem.remove_suffix(1);
    return stem != "con" && stem != "prn" && stem != "aux" && stem != "nul" && stem != "conin$" &&
           stem != "conout$" &&
           !(stem.size() == 4 && stem[3] >= '0' && stem[3] <= '9' &&
             (stem.substr(0, 3) == "com" || stem.substr(0, 3) == "lpt"));
}

// Fold only ASCII case. A stored path already uses forward slashes.
bool key_of(const uint8_t* row, char* key) {
    unsigned start = 0, i = 0;
    for (; i < pathSize && row[i]; ++i) {
        char c = char(row[i]);
        if (c < 32 || c > 126 || std::strchr("\\:*?\"<>|", c)) return false;
        if (c == '/') {
            if (!component({key + start, i - start})) return false;
            start = i + 1;
        }
        key[i] = c >= 'A' && c <= 'Z' ? char(c + 32) : c;
    }
    if (i == pathSize || !component({key + start, i - start})) return false;
    key[i] = 0;
    if (i >= 4 && !std::strcmp(key + i - 4, ".mp4")) return false;
    while (i < pathSize)
        if (row[i++]) return false;
    return true;
}

bool valid_extent(const uint8_t* e, uint64_t dir, uint64_t features) {
    const auto at = u64(e + extent::offset);
    const auto raw = u32(e + extent::bytes), stored = u32(e + extent::stored), kind = u32(e + extent::kind);
    return at >= headerSize && !(at % alignment) && at <= dir && stored && stored <= dir - at &&
           !u64(e + extent::reserved) && validCodec(features, kind, raw, stored);
}
} // namespace

struct PagePool {
    struct Tag {
        uint64_t owner = 0, age = 0;
        uint32_t number = 0;
        bool loading = false;
    };
    Tag tags[pageCount];
    uint8_t pages[pageCount][pageSize];
    std::mutex lock;
    uint64_t clock = 0, next = 0;
    unsigned readers = 0;
    Scan scan;
    Workspace slots[2], banks;
    BlockDecoder decoders[2];
};

namespace {
// Include a per-mount allowance for the enclosing Archive, shared ownership,
// and the two bounded path strings, plus registry and record scratch.
constexpr size_t reserved = ((sizeof(PagePool) + 15) & ~size_t(15)) +
                            maxReaders * (sizeof(Mpk2Reader) + 4096) + 4096;
static_assert(reserved < 2560 * 1024);
std::mutex registry;
std::weak_ptr<PagePool> shared;
} // namespace
#ifdef AMR_TEST_SWITCHES
size_t mpk2_cache_bytes() { return reserved; }
uint64_t mpk2_physical_reads() { return reads.load(); }
uint64_t mpk2_logical_extents() { return logical.load(); }
uint64_t mpk2_page_hits() { return hits.load(); }
uint64_t mpk2_page_misses() { return misses.load(); }
#endif

Mpk2Reader::~Mpk2Reader() {
    if (identity) {
        std::lock_guard<std::mutex> guard(registry);
        --pool->readers;
    }
}

bool Mpk2Reader::mount(const uint8_t* h, uint64_t size, const std::string& path, bool& settings) {
    uint8_t row[fileSize];
    std::memcpy(row, h, headerSize);
    put32(row + header::crc, 0);
    features = u64(h + header::reserved);
    if (u32(h + header::revision) != mpk2::version || !featuresValid(features, u32(h + header::partition)) ||
        u32(h + header::crc) != body_blob_crc32(row, headerSize))
        return false;
    files = u32(h + header::files);
    refs = u32(h + header::refs);
    extents = u32(h + header::extents);
    directory = u64(h + header::directory);
    const auto total = indexBytes(files, refs, extents);
    if (size > INT64_MAX || size != u64(h + header::bytes) || directory < headerSize ||
        directory % alignment || directory > size || total != size - directory || total > maxDirectory ||
        extents > refs)
        return false;
    bytes = uint32_t(total);
    {
        std::lock_guard<std::mutex> guard(registry);
        pool = shared.lock();
        if (!pool) {
            pool.reset(new PagePool);
            shared = pool;
        }
        if (pool->readers >= maxReaders) return false;
        ++pool->readers;
        identity = ++pool->next;
    }
    if ((features & coldFrames) && (!pool->decoders[0].ready() || !pool->decoders[1].ready()))
        return false;
    auto& scan = pool->scan;
    std::lock_guard<std::mutex> guard(scan.lock);
    scan.start(directory, size);
    char prior[pathSize] = {}, key[pathSize];
    uint64_t sum = 0;
    uint32_t furthest = 0;
    for (uint32_t i = 0; i < files; ++i) {
        if (!scan.next(data, row, fileSize) || !key_of(row, key) || std::strcmp(prior, key) >= 0)
            return false;
        std::strcpy(prior, key);
        if (std::strstr(key, "config/") || std::strstr(key, "localization/")) settings = true;
        const auto first = u32(row + file::first), count = u32(row + file::count);
        const auto length = u64(row + file::bytes);
        if (first > refs || count > refs - first || (!count && (first || length)) || count > length ||
            length > INT64_MAX - sum)
            return false;
        if (first + count > furthest) furthest = first + count;
        sum += length;
    }
    if (sum != u64(h + header::logical) || furthest != refs) return false;
    uint64_t expected = 0;
    for (uint32_t i = 0; i < refs; ++i) {
        if (!scan.next(data, row, refSize)) return false;
        const auto start = u64(row + ref::start);
        const auto length = u32(row + ref::bytes);
        if ((start && start != expected) || u32(row + ref::id) >= extents || !length || start > sum ||
            length > sum - start)
            return false;
        expected = start + length;
    }
    bool waves = false;
    uint64_t next = headerSize;
    for (uint32_t i = 0; i < extents; ++i) {
        if (!scan.next(data, row, extentSize) || u64(row + extent::offset) != next ||
            !valid_extent(row, directory, features))
            return false;
        waves |= u32(row + extent::kind) == Wave;
        next = (next + u32(row + extent::stored) + alignment - 1) & ~uint64_t(alignment - 1);
    }
    if (next != directory || scan.crc != u32(h + header::indexCrc)) return false;
    FileVersion a{}, b{};
    return !waves || (audio.open_fd(path) && data.version(a) && audio.version(b) && a == b);
}

bool Mpk2Reader::record(uint32_t pos, uint8_t* dst, uint32_t size, bool bank) const {
    if (pos > bytes || size > bytes - pos) return false;
    const auto& source = bank && audio.fd >= 0 ? audio : data;
    while (size) {
        const auto page = pos / pageSize, offset = pos % pageSize;
        const auto take = size < pageSize - offset ? size : pageSize - offset;
        std::unique_lock<std::mutex> guard(pool->lock);
        unsigned victim = pageCount;
        for (unsigned i = 0; i < pageCount; ++i) {
            const auto& t = pool->tags[i];
            if (t.loading) continue;
            if (t.owner == identity && t.number == page) {
                victim = i;
                break;
            }
            if (victim == pageCount || t.age < pool->tags[victim].age) victim = i;
        }
        if (victim == pageCount) {
            // All pages pinned by concurrent misses. Never wait for another I/O.
            guard.unlock();
            return source.read(directory + pos, dst, size);
        }
        auto& tag = pool->tags[victim];
        auto* buffer = pool->pages[victim];
        if (tag.owner != identity || tag.number != page) {
            COUNT(misses);
            tag.loading = true;
            guard.unlock();
            const auto left = bytes - page * pageSize;
            const bool ok =
                source.read(directory + page * pageSize, buffer, left < pageSize ? left : pageSize);
            guard.lock();
            tag.loading = false;
            tag.owner = ok ? identity : 0;
            tag.number = page;
            if (!ok) return false;
        } else
            COUNT(hits);
        tag.age = ++pool->clock;
        // The lock pins one page until its fragment is in caller-owned scratch.
        std::memcpy(dst, buffer + offset, take);
        pos += take;
        dst += take;
        size -= take;
    }
    return true;
}

bool Mpk2Reader::lower(std::string_view key, uint32_t& index) const {
    uint8_t row[fileSize];
    char folded[pathSize];
    uint32_t lo = 0, hi = files;
    while (lo < hi) {
        const auto mid = lo + (hi - lo) / 2;
        if (!record(mid * fileSize, row, fileSize) || !key_of(row, folded)) return false;
        if (std::string_view(folded) < key)
            lo = mid + 1;
        else
            hi = mid;
    }
    index = lo;
    return true;
}

Mpk2Reader::Lookup Mpk2Reader::find(std::string_view key, MpkPayload& out) const {
    uint32_t i;
    uint8_t row[fileSize];
    char folded[pathSize];
    if (key.size() >= pathSize) return Lookup::Missing;
    if (!lower(key, i)) return Lookup::Error;
    if (i == files) return Lookup::Missing;
    if (!record(i * fileSize, row, fileSize) || !key_of(row, folded)) return Lookup::Error;
    if (key != folded) return Lookup::Missing;
    // The existing version tuple uses offset/stored as the list identity.
    // MPK2 counts are 32-bit and must never pass through MpkPayload::count.
    out = {};
    out.first = u32(row + file::first);
    out.offset = out.first;
    out.stored = u32(row + file::count);
    out.raw = u64(row + file::bytes);
    out.flags = key.size() >= 4 && key.substr(key.size() - 4) == ".vap" ? 1 : coldPath(key) ? 2 : 0;
    return out.first <= refs && out.stored <= refs - out.first && out.raw <= INT64_MAX
               ? Lookup::Found : Lookup::Error;
}

bool Mpk2Reader::list(std::string_view dir, std::map<std::string, std::string>& names) const {
    std::string prefix(dir);
    if (!prefix.empty()) prefix += '/';
    uint32_t i;
    if (!lower(prefix, i)) return false;
    for (; i < files; ++i) {
        uint8_t row[fileSize];
        char folded[pathSize];
        if (!record(i * fileSize, row, fileSize) || !key_of(row, folded)) return false;
        const std::string_view key(folded);
        if (key.substr(0, prefix.size()) != prefix) break;
        const auto rest = key.substr(prefix.size());
        const auto child = rest.substr(0, rest.find('/'));
        names.emplace(std::string(child),
                      std::string(reinterpret_cast<const char*>(row) + prefix.size(), child.size()));
    }
    return true;
}

bool Mpk2Reader::locate(const MpkPayload& f, uint64_t at, uint32_t& index) const {
    uint32_t lo = f.first, hi = lo + uint32_t(f.stored);
    while (lo < hi) {
        const auto mid = lo + (hi - lo) / 2;
        uint8_t r[refSize];
        if (!record(files * fileSize + mid * refSize, r, refSize, f.flags == 1)) return false;
        if (u64(r + ref::start) <= at)
            lo = mid + 1;
        else
            hi = mid;
    }
    if (lo == f.first) return false;
    index = lo - 1;
    return true;
}

struct Mpk2Reader::Part {
    uint64_t pos;
    uint32_t raw, stored, skip, kind, crc;
};

bool Mpk2Reader::resolve(const MpkPayload& f, uint32_t index, uint64_t at, Part& part) const {
    uint8_t r[refSize], e[extentSize];
    if (index - f.first >= f.stored || !record(files * fileSize + index * refSize, r, refSize, f.flags == 1))
        return false;
    const auto start = u64(r + ref::start);
    const auto id = u32(r + ref::id), raw = u32(r + ref::bytes);
    if (start > at || at - start >= raw || raw > f.raw - start || (index == f.first) != (start == 0) ||
        (index + 1 == f.first + f.stored) != (start + raw == f.raw) || id >= extents ||
        !record(files * fileSize + refs * refSize + id * extentSize, e, extentSize, f.flags == 1) ||
        !valid_extent(e, directory, features) || raw != u32(e + extent::bytes))
        return false;
    part = {u64(e + extent::offset), raw,
            u32(e + extent::stored), uint32_t(at - start),
            u32(e + extent::kind),   u32(e + extent::crc)};
    return !(f.flags == 1 && compressed(part.kind)) && (part.kind != Zstd || f.flags == 2);
}

bool Mpk2Reader::slice(const MpkPayload& f, uint64_t at, uint64_t len, uint64_t& base) const {
    uint32_t i;
    Part part;
    if (!locate(f, at, i) || !resolve(f, i, at, part) || compressed(part.kind) || len > part.raw - part.skip)
        return false;
    base = part.pos + part.skip;
    return true;
}

bool Mpk2Reader::read(const MpkPayload& f, uint64_t at, uint8_t* dst, size_t n) const {
    uint32_t i;
    if (!locate(f, at, i)) return false;
    Part part;
    if (!resolve(f, i, at, part)) return false;
    const bool bank = audio.fd >= 0 && (f.flags == 1 || part.kind == Wave);
    if (!compressed(part.kind) && n <= part.raw - part.skip) {
        COUNT(logical);
        if (!payload(bank ? audio : data, part.pos + part.skip, dst, n)) return false;
        ME_WITNESS(witness::packed_bytes(dst, 0, n, part.pos + part.skip, n));
        return true;
    }
    auto& slots = pool->slots;
    std::unique_lock<std::mutex> guard(bank ? pool->banks.lock : slots[0].lock, std::try_to_lock);
    const unsigned slot = guard ? 0 : 1;
    auto& scratch = bank ? pool->banks : slots[slot];
    if (!guard) guard = std::unique_lock<std::mutex>(scratch.lock);
    const Source* channel = nullptr;
    unsigned count = 0;
    for (;;) {
        COUNT(logical);
        const uint32_t take = n < part.raw - part.skip ? uint32_t(n) : part.raw - part.skip;
        const auto* source = bank || (part.kind == Wave && audio.fd >= 0) ? &audio : &data;
        if (count && (compressed(part.kind) || source != channel || count == window)) {
            if (!scratch.gather(*channel, count)) return false;
            count = 0;
        }
        if (compressed(part.kind)) {
            if (bank) return false;
            auto& decoder = pool->decoders[slot];
            // Only gather whole blocks. The first half holds the compressed
            // run, the second is decode scratch. Transpose goes directly
            // into the caller's output so it cannot overwrite the next frame.
            if (!part.skip && take == part.raw && n > take &&
                !(scratch.owner == identity && scratch.decodedAt == part.pos)) {
                Part run[16];
                unsigned used = 1;
                run[0] = part;
                uint64_t end = part.pos + part.stored;
                size_t bytes = take;
                while (used < 16 && bytes < n) {
                    Part next;
                    if (!resolve(f, i + used, at + bytes, next) || next.skip) return false;
                    if (!compressed(next.kind) || next.raw > n - bytes ||
                        next.pos != ((end + alignment - 1) & ~uint64_t(alignment - 1)) ||
                        next.pos + next.stored - part.pos > blockSize) break;
                    run[used++] = next;
                    bytes += next.raw;
                    end = next.pos + next.stored;
                }
                if (used > 1) {
                    scratch.owner = 0;
                    if (!payload(*source, part.pos, scratch.buffer, size_t(end - part.pos))) return false;
                    for (unsigned j = 0; j < used; ++j) {
                        if (j) COUNT(logical);
                        const auto& block = run[j];
                        auto* input = scratch.buffer + size_t(block.pos - part.pos);
                        if (body_blob_crc32(input, block.stored) != block.crc) return false;
                        const auto* result = decoder.decode(block.kind, input, block.stored,
                                                            scratch.buffer + blockSize, block.raw, dst);
                        if (!result) return false;
                        if (result != dst) std::memcpy(dst, result, block.raw);
                        ME_WITNESS(witness::packed_bytes(dst, 0, block.raw, block.pos, block.stored));
                        dst += block.raw;
                    }
                    at += bytes;
                    n -= bytes;
                    i += used;
                    if (!n) return true;
                    if (!resolve(f, i, at, part) || part.skip) return false;
                    continue;
                }
            }
#ifdef ME_WITNESS_ACTIVE
            const bool hit = scratch.owner == identity && scratch.decodedAt == part.pos;
#endif
            const auto* output = scratch.decode(decoder, *source, identity, part.pos, part.stored,
                                                part.raw, part.crc, part.kind);
            if (!output) return false;
            ME_WITNESS(if (!hit) witness::packed_bytes(dst, part.skip, part.raw, part.pos, part.stored));
            std::memcpy(dst, output + part.skip, take);
        } else {
            channel = source;
            scratch.queue[count++] = {part.pos + part.skip, dst, take};
        }
        at += take;
        dst += take;
        n -= take;
        if (!n) return !count || scratch.gather(*channel, count);
        if (!resolve(f, ++i, at, part) || part.skip) return false;
    }
}
#undef COUNT
} // namespace amr::vfs
