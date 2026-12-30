#include "mpk2_units.h"
#include "core/mpk2_vfs_codec.h"
#include <lz4.h>
#include <zstd.h>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <fstream>
#include <memory>
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>
#elif defined(__linux__)
#include <fcntl.h>
#endif

namespace amr::mpk2 {
uint32_t crc32(const uint8_t* p, size_t n, uint32_t seed) {
    static const auto table = [] {
        std::array<uint32_t, 256> t{};
        for (unsigned i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int j = 0; j < 8; ++j) c = (c >> 1) ^ ((c & 1) ? 0xedb88320u : 0);
            t[i] = c;
        }
        return t;
    }();
    uint32_t c = ~seed;
    while (n--) c = table[(c ^ *p++) & 255] ^ (c >> 8);
    return ~c;
}

std::string key(std::string path) {
    require(!path.empty() && path.size() < pathSize, "path length");
    for (char& c : path) {
        require(c >= 32 && c <= 126 && !std::strchr(":*?\"<>|", c), "unsafe path character");
        if (c == '\\') c = '/';
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    }
    for (size_t start = 0;;) {
        auto end = path.find('/', start);
        auto part = path.substr(start, end - start);
        require(!part.empty() && part.back() != '.' && part.back() != ' ', "unsafe path component");
        auto base = part.substr(0, part.find('.'));
        while (!base.empty() && base.back() == ' ') base.pop_back();
        require(base != "con" && base != "prn" && base != "aux" && base != "nul" && base != "conin$" &&
                    base != "conout$" &&
                    !(base.size() == 4 && base[3] >= '0' && base[3] <= '9' &&
                      (base.substr(0, 3) == "com" || base.substr(0, 3) == "lpt")),
                "device path");
        if (end == std::string::npos) break;
        start = end + 1;
    }
    return path;
}

namespace {
#ifdef _WIN32
// Native host tool builds on Windows independently of the POSIX runtime.
struct Hash {
    BCRYPT_HASH_HANDLE handle{};
    Hash() {
        static struct Provider {
            BCRYPT_ALG_HANDLE alg{};
            Provider() {
                require(BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0, "SHA provider");
            }
            ~Provider() { BCryptCloseAlgorithmProvider(alg, 0); }
        } provider;
        require(BCryptCreateHash(provider.alg, &handle, nullptr, 0, nullptr, 0, 0) == 0, "SHA init");
    }
    Hash(const Hash&) = delete;
    ~Hash() { BCryptDestroyHash(handle); }
    void update(uint8_t* p, size_t n) {
        require(n <= UINT32_MAX && BCryptHashData(handle, p, ULONG(n), 0) == 0, "SHA update");
    }
    Sha256Digest digest() {
        Sha256Digest d;
        require(BCryptFinishHash(handle, d.data(), ULONG(d.size()), 0) == 0, "SHA digest");
        return d;
    }
};
#else
using Hash = Sha256;
#endif

struct Stream {
    FILE* f;
    explicit Stream(const fs::path& path, bool create = false) {
#ifdef _WIN32
        f = _wfopen(path.c_str(), create ? L"w+bx" : L"rb");
#else
        f = std::fopen(path.c_str(), create ? "w+bx" : "rb");
#endif
        if (!f) throw std::runtime_error("cannot open " + path.string());
    }
    Stream(const Stream&) = delete;
    ~Stream() {
        if (f) std::fclose(f);
    }
    void close() {
        auto* file = f;
        f = nullptr;
        require(!std::fclose(file), "close failed");
    }
    void seek(uint64_t at) {
        require(at <= INT64_MAX, "offset overflow");
#ifdef _WIN32
        require(!_fseeki64(f, int64_t(at), SEEK_SET), "seek failed");
#else
        static_assert(sizeof(off_t) >= 8, "MPK2 requires 64-bit file offsets");
        require(!fseeko(f, off_t(at), SEEK_SET), "seek failed");
#endif
    }
    void read(uint8_t* p, size_t n) { require(!n || std::fread(p, 1, n, f) == n, "short read"); }
    void readAt(uint64_t at, uint8_t* p, size_t n) {
        seek(at);
        read(p, n);
    }
    void write(const uint8_t* p, size_t n) { require(!n || std::fwrite(p, 1, n, f) == n, "short write"); }
};

std::string extension(const std::string& path) {
    const auto dot = path.find_last_of('.');
    return dot == std::string::npos ? "" : key(path).substr(dot);
}
bool special(const std::string& ext) { return ext == ".alc" || ext == ".amb" || ext == ".vap"; }
using Names = std::map<std::string, std::string>;
void insertPath(Names& names, std::string name) {
    auto normalized = key(name);
    require(name.find('\\') == std::string::npos && extension(name) != ".mp4", "noncanonical or external path");
    require(names.emplace(normalized, name).second, "duplicate normalized path");
    require(names.size() <= maxDirectory / fileSize, "file count");
}
void checkParents(const Names& names) {
    for (auto& pair : names)
        for (size_t i = pair.first.find('/'); i != std::string::npos; i = pair.first.find('/', i + 1))
            require(!names.count(pair.first.substr(0, i)), "path is both file and directory");
}
void checkSource(const fs::path& path) {
#ifdef _WIN32
    const auto attributes = GetFileAttributesW(path.c_str());
    require(attributes != INVALID_FILE_ATTRIBUTES, "cannot inspect source");
    require(!(attributes & FILE_ATTRIBUTE_REPARSE_POINT), "source symlink");
#else
    require(!fs::is_symlink(path), "source symlink");
#endif
}
bool movie(const fs::path& path) {
    // Check native code units before attempting any narrow path conversion.
    const auto& s = path.native();
    const auto n = s.size();
    return n >= 4 && s[n - 4] == '.' && (s[n - 3] == 'm' || s[n - 3] == 'M') &&
           (s[n - 2] == 'p' || s[n - 2] == 'P') && s[n - 1] == '4';
}
Names inventory(const Options& opt) {
    checkSource(opt.root);
    require(fs::is_directory(opt.root), "missing input directory");
    Names names;
    if (!opt.list.empty()) {
        checkSource(opt.list);
        std::ifstream in(opt.list);
        require(in.good(), "missing list");
        char row[pathSize + 1];
        while (in.getline(row, sizeof row)) {
            std::string line(row);
            require(line.size() + (in.eof() ? 0u : 1u) == size_t(in.gcount()), "NUL in list");
            if (!line.empty() && line.back() == '\r') line.pop_back();
            std::replace(line.begin(), line.end(), '\\', '/');
            insertPath(names, line);
        }
        require(in.eof() && !in.bad(), "list read");
        for (const auto& pair : names) {
            auto path = opt.root;
            for (const auto& part : fs::path(pair.second)) {
                path /= part;
                checkSource(path);
            }
            require(fs::is_regular_file(path), "missing listed file");
        }
    } else {
        for (const auto& entry : fs::recursive_directory_iterator(opt.root)) {
            checkSource(entry.path());
            if (entry.is_directory()) continue;
            require(entry.is_regular_file(), "special input");
            if (movie(entry.path())) continue;
            insertPath(names, entry.path().lexically_relative(opt.root).generic_string());
        }
    }
    checkParents(names);
    return names;
}

struct File {
    std::string path;
    uint64_t size = 0;
    uint32_t first = 0, count = 0;
    Sha256Digest sha{};
};
struct Ref {
    uint64_t start;
    uint32_t id, size;
};
struct Extent {
    uint64_t offset;
    uint32_t size, stored, crc;
    Kind kind;
};
// One allocation per buffer per operation. Decoding can run while comparing
// against the source, so the two streams must never share storage.
struct Scratch {
    std::unique_ptr<BlockDecoder> decoder = std::make_unique<BlockDecoder>();
    Bytes stored = Bytes(blockSize);
    Bytes decoded = Bytes(blockSize);
    Bytes source = Bytes(blockSize);
};
template <class F> void chunks(uint64_t n, F process) {
    while (n) {
        uint32_t take = n > blockSize ? blockSize : uint32_t(n);
        process(take);
        n -= take;
    }
}
uint64_t aligned(uint64_t n) {
    require(n <= INT64_MAX - alignment, "archive too large");
    return (n + alignment - 1) & ~uint64_t(alignment - 1);
}

struct Index {
    std::vector<File> files;
    std::vector<Ref> refs;
    std::vector<Extent> extents;
    uint64_t logical = 0, features = 0;
    uint64_t bytes() const {
        auto n = indexBytes(uint32_t(files.size()), uint32_t(refs.size()), uint32_t(extents.size()));
        require(n <= maxDirectory, "directory budget exceeded");
        return n;
    }
    void addSize(uint64_t n) {
        require(n <= INT64_MAX - logical, "logical size overflow");
        logical += n;
    }
    void write(Stream& out, uint64_t pos, Partition part) const {
        Bytes data(static_cast<size_t>(bytes()));
        auto* p = data.data();
        for (const auto& f : files) {
            std::memcpy(p, f.path.data(), f.path.size());
            put64(p + file::bytes, f.size);
            put32(p + file::first, f.first);
            put32(p + file::count, f.count);
            std::memcpy(p + file::sha, f.sha.data(), 32);
            p += fileSize;
        }
        for (const auto& r : refs) {
            put64(p, r.start);
            put32(p + ref::id, r.id);
            put32(p + ref::bytes, r.size);
            p += refSize;
        }
        for (const auto& e : extents) {
            put64(p, e.offset);
            put32(p + extent::bytes, e.size);
            put32(p + extent::stored, e.stored);
            put32(p + extent::crc, e.crc);
            put32(p + extent::kind, e.kind);
            p += extentSize;
        }
        uint8_t h[headerSize]{};
        std::memcpy(h, "MPK2", 4);
        put32(h + header::revision, version);
        put64(h + header::reserved, features);
        put32(h + header::files, uint32_t(files.size()));
        put32(h + header::refs, uint32_t(refs.size()));
        put32(h + header::extents, uint32_t(extents.size()));
        put32(h + header::partition, part);
        put64(h + header::directory, pos);
        put64(h + header::bytes, archiveBytes(pos, data.size()));
        put64(h + header::logical, logical);
        put32(h + header::indexCrc, crc32(data.data(), data.size()));
        put32(h + header::crc, crc32(h, sizeof h));
        out.seek(pos);
        out.write(data.data(), data.size());
        out.seek(0);
        out.write(h, sizeof h);
    }
    void load(Stream& in, uint64_t length);
};

// Compressed blocks fit in one scratch buffer. Other extents, even long
// streaming waves, pass through in chunks with an incremental stored CRC.
template <class Consume> void decode(Stream& in, const Extent& e, Scratch& scratch, Consume consume) {
    auto& buf = scratch.stored;
    in.seek(e.offset);
    uint32_t crc = 0;
    chunks(e.stored, [&](uint32_t n) {
        in.read(buf.data(), n);
        crc = crc32(buf.data(), n, crc);
        if (compressed(e.kind)) {
            require(crc == e.crc, "stored CRC");
            auto* decoded = scratch.decoder->decode(e.kind, buf.data(), n, scratch.decoded.data(), e.size);
            require(decoded != nullptr, "invalid compressed block");
            consume(decoded, e.size);
        } else
            consume(buf.data(), n);
    });
    require(crc == e.crc, "stored CRC");
}

struct Writer {
    Index index;
    Candidates whole, coldFiles, units[Wave + 1], graphics[unsigned(Family::Count)];
    Bytes planar = Bytes(blockSize), trial = Bytes(blockSize);
    std::unique_ptr<ZSTD_CCtx, decltype(&ZSTD_freeCCtx)> zstd{nullptr, ZSTD_freeCCtx};
    Stream& out;
    uint64_t pos = headerSize;
    Scratch scratch;
    const Options& options;
    Writer(Stream& stream, const Options& opt) : out(stream), options(opt) {
        if (options.zstdCold) {
            require(options.partition == Common, "cold compression requires common partition");
            zstd.reset(ZSTD_createCCtx());
            require(zstd && !ZSTD_isError(ZSTD_CCtx_setParameter(zstd.get(), ZSTD_c_compressionLevel, 9)) &&
                        !ZSTD_isError(ZSTD_CCtx_setParameter(zstd.get(), ZSTD_c_windowLog, 16)), "Zstd setup");
            index.features |= coldFrames;
        }
    }

    Sha256Digest bucket(const Sha256Digest& digest) const {
        return options.candidateKey ? options.candidateKey(digest) : digest;
    }

    bool same(Stream& src, uint32_t first, uint32_t count) {
        src.seek(0);
        auto& other = scratch.source;
        bool equal = true;
        for (uint32_t i = 0; equal && i < count; ++i)
            decode(out, index.extents[index.refs[first + i].id], scratch, [&](uint8_t* p, uint32_t n) {
                src.read(other.data(), n);
                if (std::memcmp(other.data(), p, n)) equal = false;
            });
        return equal;
    }
    const uint8_t* encode(Extent& e, Kind shuffle, bool cold) {
        auto* raw = scratch.source.data();
        const auto n = e.size;
        auto& best = scratch.stored;
        const auto lz = [&](const uint8_t* src, Bytes& dst) {
            return uint32_t(LZ4_compress_default(reinterpret_cast<const char*>(src),
                                                 reinterpret_cast<char*>(dst.data()), int(n), int(n)));
        };
        auto len = options.compress || options.transpose ? lz(raw, best) : 0;
        if (len && 100 * len < 96 * n) {
            e.kind = Lz4;
            e.stored = len;
        }
        if (options.transpose && stride(shuffle)) {
            const auto step = stride(shuffle), words = n / step;
            for (unsigned lane = 0; lane < step; ++lane)
                for (unsigned i = 0; i < words; ++i)
                    planar[lane * words + i] = raw[i * step + lane];
            std::memcpy(planar.data() + words * step, raw + words * step, n - words * step);
            // Compare even against an ordinary LZ4 block just below the raw
            // size, which would itself miss the four-percent threshold.
            const auto other = len ? len : n;
            const auto candidate = lz(planar.data(), trial);
            if (candidate && 100 * candidate < 96 * other) {
                best.swap(trial);
                e.stored = candidate;
                e.kind = shuffle;
            }
        }
        if (cold) {
            const auto bytes = ZSTD_compress2(zstd.get(), trial.data(), trial.size(), raw, n);
            if (!ZSTD_isError(bytes) && 100 * bytes < 96 * e.stored) {
                best.swap(trial);
                e.stored = uint32_t(bytes);
                e.kind = Zstd;
            }
        }
        return e.kind == Raw ? raw : best.data();
    }

    uint32_t store(Stream& src, Layout::Unit unit, Family group, bool cold) {
        auto next = uint32_t(index.extents.size());
        auto& buf = scratch.source;
        src.seek(unit.start);
        if (unit.kind >= Amb || group != Family::Other) {
            Hash hash;
            chunks(unit.size, [&](uint32_t n) {
                src.read(buf.data(), n);
                hash.update(buf.data(), n);
            });
            auto& candidates = group == Family::Other ? units[unit.kind] : graphics[unsigned(group)];
            auto id = candidates.intern(bucket(hash.digest()), next, [&](uint32_t i) {
                const auto& e = index.extents[i];
                if (e.size != unit.size) return false;
                src.seek(unit.start);
                bool equal = true;
                decode(out, e, scratch, [&](uint8_t* p, uint32_t n) {
                    src.read(buf.data(), n);
                    if (std::memcmp(buf.data(), p, n)) equal = false;
                });
                return equal;
            });
            if (id != next) return id;
            src.seek(unit.start);
        }
        Extent e{pos, unit.size, unit.size, 0, unit.kind};
        out.seek(pos);
        chunks(unit.size, [&](uint32_t n) {
            src.read(buf.data(), n);
            const auto* p = unit.kind == Raw ? encode(e, unit.shuffle, cold) : buf.data();
            if (unit.kind == Raw) n = e.stored;
            e.crc = crc32(p, n, e.crc);
            out.write(p, n);
        });
        pos = aligned(pos + e.stored);
        uint8_t zero[alignment]{};
        out.write(zero, size_t(pos - e.offset - e.stored));
        index.extents.push_back(e);
        return next;
    }
    void append(const fs::path& root, const std::string& path) {
        Stream src(root / path);
        File f{path, fs::file_size(root / path)};
        index.addSize(f.size);
        auto& buf = scratch.source;
        Hash hash;
        chunks(f.size, [&](uint32_t n) {
            src.read(buf.data(), n);
            hash.update(buf.data(), n);
        });
        f.sha = hash.digest();
        uint32_t next = uint32_t(index.files.size());
        const bool cold = options.zstdCold && coldPath(key(path));
        auto match = (cold ? coldFiles : whole).intern(bucket(f.sha), next, [&](uint32_t i) {
            const auto& prior = index.files[i];
            return prior.size == f.size && same(src, prior.first, prior.count);
        });
        if (match != next) {
            f.first = index.files[match].first;
            f.count = index.files[match].count;
        } else {
            Layout layout(extension(path), f.size, [&](uint64_t at, uint8_t* p, size_t n) { src.readAt(at, p, n); },
                          true, options.splitVsc);
            if (layout.group != Family::Other) index.features |= typedBlocks;
            if (f.size) f.first = uint32_t(index.refs.size());
            for (auto u : layout.units) {
                index.refs.push_back({u.start, store(src, u, layout.group, cold), u.size});
                ++f.count;
                index.bytes();
            }
        }
        index.files.push_back(f);
    }
};

void Index::load(Stream& in, uint64_t length) {
    uint8_t h[headerSize];
    in.read(h, sizeof h);
    auto crc = u32(h + header::crc);
    put32(h + header::crc, 0);
    require(!std::memcmp(h, "MPK2", 4) && u32(h + header::revision) == version, "MPK2 magic/version");
    require(crc32(h, sizeof h) == crc, "header CRC");
    features = u64(h + header::reserved);
    require(featuresValid(features, u32(h + header::partition)), "header flags");
    const auto nf = u32(h + header::files), nr = u32(h + header::refs), ne = u32(h + header::extents);
    uint64_t dir = u64(h + header::directory), size = indexBytes(nf, nr, ne);
    require(length == u64(h + header::bytes) && length <= INT64_MAX && dir >= headerSize && dir <= length &&
                size == length - dir && size <= maxDirectory && ne <= nr,
            "directory bounds");
    Bytes data(static_cast<size_t>(size));
    in.readAt(dir, data.data(), data.size());
    require(crc32(data.data(), data.size()) == u32(h + header::indexCrc), "directory CRC");
    auto* p = data.data();
    Names names;
    std::string previous;
    for (unsigned i = 0; i < nf; ++i, p += fileSize) {
        auto end = std::find(p, p + pathSize, 0);
        require(end != p + pathSize && std::all_of(end, p + pathSize, [](uint8_t c) { return !c; }), "path padding");
        File f{std::string(p, end), u64(p + file::bytes), u32(p + file::first), u32(p + file::count)};
        insertPath(names, f.path);
        const auto normalized = key(f.path);
        require(previous < normalized, "directory order");
        previous = normalized;
        std::memcpy(f.sha.data(), p + file::sha, 32);
        require(f.first <= nr && f.count <= nr - f.first && (f.count || (!f.first && !f.size)), "file refs");
        addSize(f.size);
        files.push_back(f);
    }
    checkParents(names);
    require(logical == u64(h + header::logical), "logical total");
    for (unsigned i = 0; i < nr; ++i, p += refSize) {
        Ref r{u64(p), u32(p + ref::id), u32(p + ref::bytes)};
        require(r.id < ne && r.size, "reference bounds");
        refs.push_back(r);
    }
    uint64_t at = headerSize;
    for (unsigned i = 0; i < ne; ++i, p += extentSize) {
        Extent e{u64(p), u32(p + extent::bytes), u32(p + extent::stored), u32(p + extent::crc),
                 Kind(u32(p + extent::kind))};
        require(e.offset == at && at <= dir && e.stored && e.stored <= dir - at && e.size &&
                    !u64(p + extent::reserved),
                "physical range or flags");
        require(validCodec(features, e.kind, e.size, e.stored), "codec size");
        at += e.stored;
        const auto pad = size_t(aligned(at) - at);
        require(pad <= dir - at, "padding bounds");
        if (pad) {
            uint8_t bytes[alignment];
            in.readAt(at, bytes, pad);
            for (size_t j = 0; j < pad; ++j) require(!bytes[j], "extent padding");
            at += pad;
        }
        extents.push_back(e);
    }
    require(at == dir, "unclaimed data");
}

// A table can cross shared and compressed blocks. Never materialize
// graphics payloads just to reconstruct the expected extent boundaries.
Layout recover(Stream& in, const Index& index, const File& f, Scratch& scratch) {
    return Layout(extension(f.path), f.size, [&](uint64_t at, uint8_t* p, size_t n) {
        auto begin = index.refs.begin() + static_cast<std::ptrdiff_t>(f.first);
        auto end = begin + static_cast<std::ptrdiff_t>(f.count);
        auto it = std::upper_bound(begin, end, at, [](uint64_t off, const Ref& r) { return off < r.start; });
        require(it != begin, "missing metadata");
        --it;
        while (n) {
            require(it != end && at >= it->start && at - it->start < it->size, "metadata range");
            const auto& e = index.extents[it->id];
            const auto skip = size_t(at - it->start);
            const auto take = n < it->size - skip ? n : it->size - skip;
            if (compressed(e.kind)) {
                decode(in, e, scratch, [&](const uint8_t* data, uint32_t) {
                    std::memcpy(p, data + skip, take);
                });
            } else {
                in.readAt(e.offset + skip, p, take);
            }
            p += take;
            n -= take;
            at += take;
            ++it;
        }
    }, (index.features & typedBlocks) != 0,
       // Fine VSC starts with the 96-byte header. Every valid VSC is
       // longer than this, so the two layouts are unambiguous.
       !f.count || index.refs[f.first].size == 96);
}

unsigned priority(const std::string& ext, bool typed) {
    return special(ext) ? 0 : typed && family(ext) != Family::Other ? 1 : 2;
}

void validate(Stream& in, const Index& index, Stats& stats) {
    std::map<uint32_t, const File*> lists;
    std::vector<bool> used(index.extents.size());
    Scratch scratch;
    uint64_t claimed = 0;
    bool empty = false;
    // Typed representatives are checked first, even for an identical file
    // with an unrelated extension sorted earlier in the directory.
    for (unsigned pass : {0, 1, 2})
        for (const auto& f : index.files) {
            auto ext = extension(f.path);
            if (priority(ext, index.features & typedBlocks) != pass) continue;
            const bool typed = special(ext);
            const bool cold = coldPath(key(f.path));
            if (!f.count) {
                require(!typed, "empty typed file");
                if (empty) ++stats.aliases;
                empty = true;
                continue;
            }
            auto [it, unique] = lists.emplace(f.first, &f);
            const File& prior = *it->second;
            if (!unique) {
                require(prior.count == f.count && prior.size == f.size && prior.sha == f.sha, "invalid alias");
                ++stats.aliases;
                stats.aliasBytes += f.size;
                if (pass == 2) {
                    require(!(index.features & coldFrames) || cold || !coldPath(key(prior.path)),
                            "cold alias in hot file");
                    continue;
                }
            } else {
                auto next = std::next(it);
                require(next == lists.end() || f.first + f.count <= next->first, "overlapping lists");
                if (it != lists.begin()) {
                    auto prev = std::prev(it)->second;
                    require(prev->first + prev->count <= f.first, "partial list alias");
                }
                claimed += f.count;
            }
            uint64_t at = 0;
            for (uint32_t j = 0; j < f.count; ++j) {
                auto& r = index.refs[f.first + j];
                require(r.start == at && r.size <= f.size - at && index.extents[r.id].size == r.size,
                        "logical range");
                at += r.size;
            }
            require(at == f.size, "file coverage");
            auto layout = recover(in, index, f, scratch);
            require(layout.units.size() == f.count, "unit count");
            stats.waves += layout.waveRows;
            for (uint32_t j = 0; j < f.count; ++j) {
                auto& r = index.refs[f.first + j];
                auto& u = layout.units[j];
                Kind kind = index.extents[r.id].kind;
                require(u.start == r.start && u.size == r.size && (kind == u.kind || (u.kind == Raw &&
                        (kind == Lz4 || (layout.group != Family::Other && stride(kind)) || (cold && kind == Zstd)))),
                        "wrong unit boundary or codec");
                if (!unique) continue;
                ++stats.units[kind];
                if (used[r.id]) {
                    require((kind >= Amb && kind <= Wave) || layout.group != Family::Other, "shared non-unit");
                    ++stats.reused[kind];
                    stats.saved[kind] += r.size;
                } else if (kind == Lz4)
                    ++stats.lz4;
                used[r.id] = true;
            }
        }
    require(claimed == index.refs.size() && std::find(used.begin(), used.end(), false) == used.end(),
            "unused records");
}
} // namespace

void pack(const fs::path& output, const Options& options) {
    require(options.partition <= Language, "partition");
    auto root = fs::canonical(options.root);
    auto parent = fs::canonical(output.parent_path().empty() ? "." : output.parent_path());
    for (auto dir = parent;; dir = dir.parent_path()) {
        require(!fs::equivalent(dir, root), "archive must be outside source");
        if (dir == dir.root_path()) break;
    }
    const auto names = inventory(options);
    require(!fs::exists(output), "archive already exists");
    auto temp = output;
    temp += ".tmp-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    Stream out(temp, true);
    try {
        Writer writer(out, options);
        for (unsigned pass : {0, 1, 2})
            for (const auto& pair : names)
                if (priority(extension(pair.second), true) == pass) writer.append(root, pair.second);
        auto& files = writer.index.files;
        std::sort(files.begin(), files.end(), [](const File& a, const File& b) { return key(a.path) < key(b.path); });
        writer.index.write(out, writer.pos, options.partition);
        out.close();
        // Atomic publication without replacing a competing writer's file.
#ifdef _WIN32
        require(MoveFileW(temp.c_str(), output.c_str()) != 0, "cannot publish archive");
#elif defined(__linux__)
        require(renameat2(AT_FDCWD, temp.c_str(), AT_FDCWD, output.c_str(), RENAME_NOREPLACE) == 0,
                "cannot publish archive");
#elif defined(__APPLE__)
        require(renamex_np(temp.c_str(), output.c_str(), RENAME_EXCL) == 0, "cannot publish archive");
#else
        fs::create_hard_link(temp, output);
        fs::remove(temp);
#endif
    } catch (...) {
        if (out.f) {
            std::fclose(out.f);
            out.f = nullptr;
        }
        std::error_code ec;
        fs::remove(temp, ec);
        throw;
    }
}

Stats verify(const fs::path& archive, const Options& source, const fs::path& extract) {
    Stream in(archive);
    Index index;
    Stats stats;
    stats.packed = fs::file_size(archive);
    index.load(in, stats.packed);
    stats.logical = index.logical;
    stats.index = index.bytes();
    stats.files = index.files.size();
    stats.refs = index.refs.size();
    stats.extents = index.extents.size();
    validate(in, index, stats);
    if (!source.root.empty()) {
        auto names = inventory(source);
        require(names.size() == index.files.size(), "source path count");
        for (const auto& f : index.files) {
            auto it = names.find(key(f.path));
            require(it != names.end() && it->second == f.path && fs::file_size(source.root / f.path) == f.size,
                    "source path or size mismatch");
        }
    }
    Scratch scratch;
    auto& buf = scratch.source;
    if (!extract.empty()) require(fs::create_directory(extract), "destination already exists");
    try {
        for (const auto& f : index.files) {
            std::unique_ptr<Stream> src, dst;
            if (!source.root.empty()) src = std::make_unique<Stream>(source.root / f.path);
            if (!extract.empty()) {
                auto target = extract / f.path;
                fs::create_directories(target.parent_path());
                dst = std::make_unique<Stream>(target, true);
            }
            Hash hash;
            for (uint32_t j = 0; j < f.count; ++j) {
                auto& e = index.extents[index.refs[f.first + j].id];
                decode(in, e, scratch, [&](uint8_t* p, uint32_t n) {
                    hash.update(p, n);
                    if (src) {
                        src->read(buf.data(), n);
                        require(!std::memcmp(buf.data(), p, n), "source bytes mismatch");
                    }
                    if (dst) dst->write(p, n);
                });
            }
            require(hash.digest() == f.sha, "logical SHA-256 mismatch");
            if (dst) dst->close();
        }
    } catch (...) {
        std::error_code ec;
        if (!extract.empty()) fs::remove_all(extract, ec);
        throw;
    }
    return stats;
}
} // namespace amr::mpk2
