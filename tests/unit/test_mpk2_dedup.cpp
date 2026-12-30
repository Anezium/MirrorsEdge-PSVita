#include "test.h"
#include "../../tools/mpk2_units.h"
#include "core/lz_block.h"
#include "core/mpk2_vfs_codec.h"
#include <algorithm>
#include <chrono>
#include <cstring>
#include <fstream>
#include <random>
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#include <winioctl.h>
#endif

namespace {
using namespace amr::mpk2;
using Bytes = std::vector<uint8_t>;

void write(const fs::path& path, const Bytes& b) {
    std::ofstream out(path, std::ios::binary);
    if (!b.empty()) out.write(reinterpret_cast<const char*>(b.data()), b.size());
    CHECK(out.good());
}
Bytes read(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    CHECK(in.good());
    return {std::istreambuf_iterator<char>(in), {}};
}
template <class F> bool rejects(F run) {
    try {
        run();
    } catch (const std::exception&) {
        return true;
    }
    return false;
}
struct Fixture {
    fs::path dir = fs::temp_directory_path() /
                   ("mpk2-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::path root = dir / "src", archive = dir / "out.mpk2";
    Options options{root, {}, Chapter, true};
    Fixture() {
        if (!fs::create_directories(root)) throw std::runtime_error("temp");
    }
    ~Fixture() { fs::remove_all(dir); }
};
void word(Bytes& b, size_t at, uint32_t v) { put32(b.data() + at, v); }

Bytes amb(uint8_t tag, uint32_t length = 4) {
    Bytes b(260);
    std::memcpy(b.data(), "AMB1", 4);
    word(b, 4, 3);
    b[8] = tag;
    word(b, 144, 3);
    word(b, 148, 2);
    word(b, 152, 260);
    word(b, 156, 260 + 2 * length);
    for (unsigned i = 0; i < 3; ++i) {
        size_t at = 176 + 20 * i;
        word(b, at + 12, i);
        word(b, at + 16, 260 + length * i);
        if (i == 2) break;
        word(b, at, length);
        word(b, at + 4, 1);
        word(b, at + 8, length);
        word(b, 236 + 12 * i, length);
        word(b, 240 + 12 * i, length);
        b.insert(b.end(), length, i ? tag : 7);
        word(b, 244 + 12 * i, crc32(b.data() + 260 + length * i, length));
    }
    word(b, 172, crc32(b.data(), 260));
    return b;
}
Bytes alc(uint8_t transform) {
    // Key, Front, two meshes, one sum, instance, TLAS, order, ranks.
    constexpr unsigned small = 176 + 80 + 8 + 128 + 28 + 4 + 8;
    constexpr unsigned front = small + 76 + 44;
    Bytes b(front + 4204);
    std::memcpy(b.data(), "ALC3", 4);
    word(b, 4, 7);
    word(b, 8, uint32_t(b.size()));
    word(b, 12, 8);
    word(b, 16, 350);
    word(b, 20, 2);
    word(b, 28, 3);
    word(b, 136, 2);
    word(b, 140, 2);
    word(b, 144, 2);
    word(b, 148, 1);
    word(b, 152, 1);
    word(b, 168, front);
    word(b, 172, 1);
    for (unsigned i = 0; i < 2; ++i) {
        size_t at = 176 + 40 * i;
        word(b, at + 16, i * 3);
        word(b, at + 20, i ? 347 : 3);
        word(b, at + 24, i);
        word(b, at + 28, 1);
        word(b, at + 32, i);
        word(b, at + 36, 1);
    }
    b[264 + 24] = transform;
    b[small] = 123;
    b[front] = 234;
    return b;
}
Bytes vap(uint8_t gain, void (*edit)(Bytes&) = nullptr) {
    constexpr uint32_t size = 260 * 300;
    Bytes index(8);
    word(index, 0, 3);
    word(index, 4, 1);
    for (unsigned i = 0; i < 4; ++i) {
        const size_t at = index.size();
        index.resize(at + 7 + (i == 3 ? 8 : 40));
        word(index, at, 3);
        index[at + 4] = 'a';
        index[at + 5] = '|';
        index[at + 6] = uint8_t('a' + i);
        if (i == 3) {
            word(index, at + 7, 1);
            break;
        }
        word(index, at + 7, i == 1 ? size : 0);
        word(index, at + 11, size);
        word(index, at + 19, 22050);
        word(index, at + 23, 1);
        word(index, at + 27, 300 * 512);
        word(index, at + 39, 0x3f800000 + gain);
        word(index, at + 43, 0x3f800000);
    }
    if (edit) edit(index);
    Bytes packed, b(20);
    CHECK(amr::lz4_block_encode(index.data(), index.size(), &packed));
    std::memcpy(b.data(), "VAP1", 4);
    word(b, 4, uint32_t(packed.size()));
    word(b, 8, 2 * size);
    word(b, 12, crc32(index.data(), index.size()));
    word(b, 16, uint32_t(index.size()));
    b.insert(b.end(), packed.begin(), packed.end());
    b.insert(b.end(), size, 90);
    b.insert(b.end(), size, gain);
    return b;
}

TEST(mpk2_bucket_compares_bytes) {
    Candidates c;
    const amr::Sha256Digest collision{};
    CHECK_EQ(c.intern(collision, 0, [](unsigned) { return false; }), 0u);
    CHECK_EQ(c.intern(collision, 1, [](unsigned) { return false; }), 1u);
    CHECK_EQ(c.intern(collision, 2, [](unsigned i) { return i == 1; }), 1u);
    CHECK_EQ(c.intern(collision, 2, [](unsigned i) { return i == 0; }), 0u);
}
TEST(mpk2_lossless_units_and_boundaries) {
    Fixture t;
    for (unsigned i = 1; i <= 2; ++i) {
        std::string name = std::to_string(i);
        write(t.root / (name + ".amb"), amb(i));
        write(t.root / (name + ".alc"), alc(i));
        write(t.root / (name + ".vap"), vap(i));
    }
    write(t.root / "film.MP4", {1});
    write(t.root / "empty", {});
    write(t.root / "one", {255});
    write(t.root / "compress", Bytes(65536, 12));
    fs::create_directory(t.root / "sub");
    for (unsigned seed : {137u, 11971u, 33123u}) {
        std::mt19937 gen(seed);
        Bytes data(65537 + seed % 3);
        for (auto& b : data) b = uint8_t(gen());
        write(t.root / std::to_string(seed), data);
        write(t.root / "sub" / std::to_string(seed), data);
    }
    pack(t.archive, t.options);
    CHECK(rejects([&] { pack(t.archive, t.options); }));
    auto s = verify(t.archive, t.options);
    CHECK_EQ(s.files, 15u);
    CHECK_EQ(s.aliases, 3u);
    CHECK_EQ(s.reused[Amb], 1u);
    CHECK_EQ(s.saved[Amb], 4u);
    CHECK_EQ(s.reused[Mesh], 2u);
    CHECK_EQ(s.saved[Mesh], 4280u);
    CHECK_EQ(s.reused[Wave], 1u);
    CHECK_EQ(s.waves, 6u);
    CHECK_EQ(s.saved[Wave], 78000u);
    CHECK_EQ(s.lz4, 1u);
    auto dest = t.dir / "out";
    verify(t.archive, {}, dest);
    CHECK(!fs::exists(dest / "film.MP4"));
    CHECK(rejects([&] { verify(t.archive, {}, dest); }));
    for (const auto& entry : fs::recursive_directory_iterator(t.root))
        if (entry.is_regular_file() && entry.path().extension() != ".MP4")
            CHECK(read(entry.path()) == read(dest / entry.path().lexically_relative(t.root)));
    write(t.root / "one", {254});
    CHECK(rejects([&] { verify(t.archive, t.options); }));
    write(t.root / "extra", {});
    CHECK(rejects([&] { verify(t.archive, t.options); }));
    auto b = read(t.archive);
    size_t off = size_t(u64(b.data() + 24)) + fileSize * s.files + refSize * s.refs;
    unsigned waves = 0;
    for (size_t i = 0; i < s.extents; ++i, off += extentSize) {
        const auto* e = b.data() + off;
        auto kind = u32(e + 20);
        size_t at = size_t(u64(e));
        if (kind == Wave) {
            ++waves;
            CHECK_EQ(u32(e + 8), 78000u);
            CHECK_EQ(u32(e + 12), 78000u);
            CHECK(std::all_of(b.begin() + at, b.begin() + at + 78000, [&](uint8_t v) { return v == b[at]; }));
        }
        if (kind == Wave || kind == Amb || kind == Mesh || kind == Lz4) {
            b[at] ^= 1;
            write(t.archive, b);
            CHECK(rejects([&] { verify(t.archive); }));
            b[at] ^= 1;
        }
    }
    CHECK_EQ(waves, 3u);
}

void seal(Bytes& b) {
    auto offset = size_t(u64(b.data() + 24));
    word(b, 48, crc32(b.data() + offset, b.size() - offset));
    word(b, 52, 0);
    word(b, 52, crc32(b.data(), 64));
}
TEST(mpk2_rejects_bad_directory_even_with_repaired_crc) {
    Fixture t;
    write(t.root / "a", {1, 2, 3});
    write(t.root / "b", {4, 5, 6});
    pack(t.archive, t.options);
    auto good = read(t.archive);
    size_t d = size_t(u64(good.data() + 24)), r = d + 2 * fileSize, e = r + 2 * refSize;
    auto bad = [&](Bytes b, bool repair = true) {
        if (repair) seal(b);
        write(t.archive, b);
        CHECK(rejects([&] { verify(t.archive); }));
    };
    for (size_t n : {size_t(0), size_t(63), d, good.size() - 1}) bad(Bytes(good.begin(), good.begin() + n), false);
    auto b = good;
    b[3] = '1';
    bad(b);
    b = good;
    b[4]++;
    bad(b);
    b = good;
    b[52] ^= 1;
    bad(b, false);
    b = good;
    b[d] ^= 1;
    bad(b, false);
    b = good;
    b[d + 272] ^= 1;
    bad(b);
    b = good;
    b[d + fileSize] = 'A';
    bad(b);
    b = good;
    b[d] = '.';
    bad(b);
    b = good;
    b[e + 16] ^= 1;
    bad(b);
    b = good;
    put64(b.data() + e, UINT64_MAX);
    bad(b);
    b = good;
    put64(b.data() + e + extentSize, 64);
    bad(b);
    b = good;
    put64(b.data() + r, UINT64_MAX);
    bad(b);
    b = good;
    word(b, r + 8, UINT32_MAX);
    bad(b);
    b = good;
    word(b, d + 264, UINT32_MAX);
    bad(b);
    b = good;
    word(b, e + 12, UINT32_MAX);
    bad(b);
    b = good;
    word(b, 12, UINT32_MAX);
    bad(b);
    b = good;
    b[67] = 1;
    bad(b);
    b = good;
    b.push_back(0);
    bad(b);
    b = good;
    put64(b.data() + 24, UINT64_MAX);
    word(b, 52, 0);
    word(b, 52, crc32(b.data(), 64));
    bad(b, false);
}
TEST(mpk2_wave_split_with_valid_checksums) {
    Fixture t;
    write(t.root / "bank.vap", vap(1));
    pack(t.archive, t.options);
    auto b = read(t.archive);
    size_t d = size_t(u64(b.data() + 24)), r = d + fileSize;
    CHECK_EQ(u32(b.data() + 12), 3u);
    CHECK_EQ(u32(b.data() + 16), 3u);
    // Split the last raw wave on an aligned byte. Payload, logical SHA,
    // sizes and both CRCs stay correct. The bank's index must veto this.
    const size_t last = r + 3 * refSize + 2 * extentSize;
    const auto at = size_t(u64(b.data() + last));
    const auto start = u64(b.data() + r + 2 * refSize);
    const uint32_t first = 65536, second = 78000 - first;
    b.insert(b.begin() + r + 3 * refSize, refSize, 0);
    b.resize(b.size() + extentSize);
    word(b, 12, 4);
    word(b, 16, 4);
    put64(b.data() + 32, b.size());
    word(b, d + 268, 4);
    word(b, r + 2 * refSize + 12, first);
    put64(b.data() + r + 3 * refSize, start + first);
    word(b, r + 3 * refSize + 8, 3);
    word(b, r + 3 * refSize + 12, second);
    size_t a = last + refSize, z = a + extentSize;
    word(b, a + 8, first);
    word(b, a + 12, first);
    word(b, a + 16, crc32(b.data() + at, first));
    put64(b.data() + z, at + first);
    word(b, z + 8, second);
    word(b, z + 12, second);
    word(b, z + 16, crc32(b.data() + at + first, second));
    word(b, z + 20, Wave);
    seal(b);
    write(t.archive, b);
    bool rejected = false;
    try {
        verify(t.archive);
    } catch (const std::runtime_error& error) {
        rejected = std::string(error.what()) == "unit count";
    }
    CHECK(rejected);
}
TEST(mpk2_empty_archive_known_sha_and_off_place) {
    Fixture t;
    CHECK(rejects([&] { pack(t.root / "self", t.options); }));
    pack(t.archive, t.options);
    CHECK_EQ(verify(t.archive, t.options).packed, 64u);
    fs::remove(t.archive);
    write(t.root / "a", {'a', 'b', 'c'});
    write(t.root / "zero", {});
    write(t.root / "zero2", {});
    pack(t.archive, t.options);
    CHECK_EQ(verify(t.archive).aliases, 1u);
    auto b = read(t.archive);
    auto d = size_t(u64(b.data() + 24));
    constexpr uint8_t abc[] = {0xba, 0x78, 0x16, 0xbf, 0x8f, 0x01, 0xcf, 0xea, 0x41, 0x41, 0x40,
                               0xde, 0x5d, 0xae, 0x22, 0x23, 0xb0, 0x03, 0x61, 0xa3, 0x96, 0x17,
                               0x7a, 0x9c, 0xb4, 0x10, 0xff, 0x61, 0xf2, 0x00, 0x15, 0xad};
    CHECK(!std::memcmp(b.data() + d + 272, abc, 32));
    CHECK_EQ(crc32(reinterpret_cast<const uint8_t*>("123456789"), 9), 0xcbf43926u);
    b[64] ^= 1;
    word(b, d + 3 * fileSize + refSize + 16, crc32(b.data() + 64, 3));
    seal(b);
    write(t.archive, b);
    CHECK(rejects([&] { verify(t.archive, {}, t.dir / "bad"); }));
    CHECK(!fs::exists(t.dir / "bad"));
}

TEST(mpk2_paths_and_invalid_units) {
    Fixture t;
    CHECK(key("SUB\\FiLe") == key("sub/file"));
    for (auto path : {"../bad", "/abs", "a//b", "a:b", "CON", "x/./y", "foo.", "a/..", "dir/ "})
        CHECK(rejects([&] { key(path); }));
    fs::create_directory(t.root / "sub");
    write(t.root / "sub/file", {42});
    t.options.list = t.dir / "list";
    std::ofstream(t.options.list) << "sub/file\nSUB\\FILE\n";
    CHECK(rejects([&] { pack(t.archive, t.options); }));
    t.options.list.clear();
    auto invalid = amb(1);
    word(invalid, 192, 261);
    word(invalid, 172, 0);
    word(invalid, 172, crc32(invalid.data(), 260));
    write(t.root / "section.amb", invalid);
    CHECK(rejects([&] { pack(t.archive, t.options); }));
    fs::remove(t.root / "section.amb");
    if (fs::exists(t.archive)) fs::remove(t.archive);
    for (auto suffix : {"amb", "alc", "vap"}) {
        auto path = t.root / suffix;
        path += std::string(".") + suffix;
        auto data = suffix[1] == 'm' ? amb(1) : suffix[1] == 'l' ? alc(1) : vap(1);
        data.pop_back();
        write(path, data);
        CHECK(rejects([&] { pack(t.archive, t.options); }));
        CHECK(!fs::exists(t.archive));
        fs::remove(path);
    }
}

template <class F> bool failsWith(const char* reason, F run) {
    try {
        run();
    } catch (const std::runtime_error& e) {
        return e.what() == std::string(reason);
    }
    return false;
}

TEST(mpk2_archive_seek_limit) {
    CHECK_EQ(archiveBytes(INT64_MAX - 32, 32), uint64_t(INT64_MAX));
    CHECK(failsWith("archive size overflow", [] { archiveBytes(INT64_MAX - 31, 32); }));
}

TEST(mpk2_resealed_path_needs_source) {
    Fixture t;
    write(t.root / "a", {42});
    pack(t.archive, t.options);
    auto b = read(t.archive);
    const auto d = size_t(u64(&b[24]));
    b[d] = 'b';
    seal(b);
    write(t.archive, b);
    CHECK_EQ(verify(t.archive).files, 1u);
    CHECK(failsWith("source path or size mismatch", [&] { verify(t.archive, t.options); }));
}

TEST(mpk2_kind_resealed) {
    for (bool bank : {false, true}) {
        Fixture t;
        write(t.root / (bank ? "a.vap" : "a.amb"), bank ? vap(2) : amb(2));
        pack(t.archive, t.options);
        auto b = read(t.archive);
        const size_t refs = size_t(u64(&b[24])) + fileSize;
        const size_t extents = refs + 3 * refSize;
        const auto id = u32(&b[refs + refSize + ref::id]);
        for (auto k : {Raw, Metadata, bank ? Amb : Wave}) {
            if (bank && k == Raw) continue; // Too large for a Raw block.
            word(b, extents + id * extentSize + extent::kind, k);
            seal(b);
            write(t.archive, b);
            CHECK(failsWith("wrong unit boundary or codec", [&] { verify(t.archive); }));
        }
    }
}

TEST(mpk2_shared_private_extent) {
    for (bool typed : {false, true}) {
        Fixture t;
        const auto data = typed ? amb(2) : Bytes{1, 2, 3};
        write(t.root / (typed ? "a.amb" : "a"), data);
        write(t.root / (typed ? "b.amb" : "b"), data);
        pack(t.archive, t.options);
        auto b = read(t.archive);
        // Turn an alias into a separate reference list sharing the original
        // physical Raw or Metadata extent. All logical digests stay valid.
        const size_t d = size_t(u64(&b[24])), r = d + 2 * fileSize;
        const uint32_t n = u32(&b[12]);
        Bytes copy(&b[r], &b[r + n * refSize]);
        b.insert(b.begin() + r, copy.begin(), copy.end());
        word(b, d + fileSize + file::first, n);
        word(b, 12, 2 * n);
        put64(&b[32], b.size());
        seal(b);
        write(t.archive, b);
        CHECK(failsWith("shared non-unit", [&] { verify(t.archive); }));
    }
}

TEST(mpk2_independent_unit_boundaries) {
    Fixture t;
    auto bank = vap(90);
    write(t.root / "a.amb", amb(7, 4096));
    write(t.root / "b.alc", alc(1));
    write(t.root / "c.vap", bank);
    pack(t.archive, t.options);
    auto b = read(t.archive);
    // Derive expected lengths from the fixture, independently of Layout.
    // 176 + 80 + 8 + 132 + 28 + 8 = 432, followed by a 76-byte mesh.
    const size_t d = size_t(u64(&b[24]));
    const uint32_t n = u32(&b[12]);
    const size_t r = d + 3 * fileSize, e = r + n * refSize;
    CHECK_EQ(n, 10u);
    unsigned i = 0;
    auto check = [&](uint64_t at, uint32_t bytes, Kind kind) {
        const size_t row = r + refSize * i++;
        CHECK_EQ(u64(&b.at(row)), at);
        CHECK_EQ(u32(&b.at(row + 12)), bytes);
        const size_t extentRow = e + extentSize * u32(&b.at(row + 8));
        CHECK_EQ(u32(&b.at(extentRow + 12)), bytes);
        CHECK_EQ(u32(&b.at(extentRow + 20)), kind);
    };
    check(0, 260, Metadata);
    check(260, 4096, Amb);
    check(4356, 4096, Amb);
    check(0, 432, Metadata);
    check(432, 76, Mesh);
    check(508, 44, Metadata);
    check(552, 4204, Mesh);
    const auto indexEnd = 20 + u32(&bank[4]);
    check(0, indexEnd, Metadata);
    check(indexEnd, 78000, Wave);
    check(indexEnd + 78000, 78000, Wave);
    if (u32(&b.at(e + extentSize + extent::kind)) != Amb) return;
    auto stats = verify(t.archive, t.options);
    CHECK_EQ(stats.lz4, 0u);
    CHECK_EQ(stats.reused[Amb], 1u);
    CHECK_EQ(stats.saved[Amb], 4096u);
    CHECK_EQ(stats.reused[Wave], 1u);
    CHECK_EQ(stats.saved[Wave], 78000u);
}

TEST(mpk2_forced_file_collision) {
    Fixture t;
    Bytes first(65537, 1), second = first;
    second.back() = 2;
    write(t.root / "a", first);
    write(t.root / "b", second);
    write(t.root / "c", second);
    unsigned keys = 0;
    t.options.candidateKey = [&](const auto&) {
        ++keys;
        return amr::Sha256Digest{};
    };
    pack(t.archive, t.options);
    CHECK_EQ(keys, 3u);
    CHECK(!rejects([&] { CHECK_EQ(verify(t.archive, t.options).aliases, 1u); }));
}

TEST(mpk2_forced_unit_collision) {
    Fixture t;
    write(t.root / "a.amb", amb(3, 4096));
    unsigned keys = 0;
    t.options.candidateKey = [&](const auto&) {
        ++keys;
        return amr::Sha256Digest{};
    };
    pack(t.archive, t.options);
    CHECK_EQ(keys, 3u);
    CHECK(!rejects([&] { CHECK_EQ(verify(t.archive, t.options).reused[Amb], 0u); }));
}

TEST(mpk2_atomic_no_clobber) {
    Fixture t;
    write(t.root / "a", {1});
    // A competing publisher wins while the packer is still streaming.
    t.options.candidateKey = [&](const auto& digest) {
        CHECK(!fs::exists(t.archive));
        write(t.archive, {42});
        return digest;
    };
    CHECK(rejects([&] { pack(t.archive, t.options); }));
    CHECK(read(t.archive) == Bytes{42});
    for (const auto& entry : fs::directory_iterator(t.dir))
        CHECK(entry.path() == t.archive || entry.path() == t.root);
}

TEST(mpk2_prefix_and_movie_list) {
    Fixture t;
    write(t.root / "film.Mp4", {1});
    t.options.list = t.dir / "list";
    std::ofstream(t.options.list) << "film.Mp4\n";
    CHECK(failsWith("noncanonical or external path", [&] { pack(t.archive, t.options); }));
    fs::remove(t.archive);
    t.options.list.clear();
    write(t.root / "a", {1});
    write(t.root / "bxx", {2});
    pack(t.archive, t.options);
    auto b = read(t.archive);
    const size_t d = size_t(u64(&b[24]));
    std::memcpy(&b[d + fileSize], "a/b", 3);
    seal(b);
    write(t.archive, b);
    CHECK(failsWith("path is both file and directory", [&] { verify(t.archive); }));
}

TEST(mpk2_movie_excluded_before_path_validation) {
    Fixture t;
    write(t.root / fs::u8path(u8"caf\u00e9.Mp4"), {1});
    write(t.root / "a", {1});
    CHECK(!rejects([&] { pack(t.archive, t.options); }));
    if (fs::exists(t.archive)) CHECK_EQ(verify(t.archive, t.options).files, 1u);
}

#ifdef _WIN32
// Mount-point reparse data for an unprivileged NTFS directory junction.
void junction(const fs::path& link, const fs::path& target) {
    fs::create_directory(link);
    const auto name = L"\\??\\" + fs::absolute(target).native();
    const auto bytes = uint16_t(name.size() * sizeof(wchar_t));
    Bytes data(16 + bytes + 4);
    word(data, 0, IO_REPARSE_TAG_MOUNT_POINT);
    word(data, 4, uint32_t(data.size() - 8));
    word(data, 8, uint32_t(bytes) << 16);
    word(data, 12, bytes + 2);
    std::memcpy(&data[16], name.data(), bytes);
    auto h = CreateFileW(link.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                         FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    DWORD result = 0;
    const auto ok = DeviceIoControl(h, FSCTL_SET_REPARSE_POINT, data.data(), DWORD(data.size()),
                                    nullptr, 0, &result, nullptr);
    CloseHandle(h);
    CHECK(ok);
}
#endif

TEST(mpk2_reject_source_links) {
    Fixture t;
    auto external = t.dir / "outside", link = t.root / "link";
    fs::create_directory(external);
    write(external / "data", {42});
#ifdef _WIN32
    junction(link, external);
#else
    fs::create_directory_symlink(external, link);
#endif
    CHECK(fs::is_regular_file(link / "data"));
    CHECK(failsWith("source symlink", [&] { pack(t.archive, t.options); }));
    fs::remove(t.archive);
    t.options.list = t.dir / "list";
    std::ofstream(t.options.list) << "link/data\n";
    CHECK(failsWith("source symlink", [&] { pack(t.archive, t.options); }));
    fs::remove(link);
    CHECK(fs::exists(external / "data"));
}

void invalidUnit(const char* name, const Bytes& data, const char* message) {
    Fixture t;
    write(t.root / name, data);
    CHECK(failsWith(message, [&] { pack(t.archive, t.options); }));
    for (const auto& entry : fs::directory_iterator(t.dir)) CHECK(entry.path() == t.root);
}

TEST(mpk2_amb_crc_and_alc_indices) {
    auto a = amb(2);
    a[172] ^= 1;
    invalidUnit("a.amb", a, "AMB1 header CRC");
    for (auto field : {16, 24, 32}) {
        auto mesh = alc(1);
        word(mesh, 216 + field, 0);
        invalidUnit("m.alc", mesh, "ALC3 mesh indices");
    }
}

TEST(mpk2_vap_records) {
    // Wave rows start at 15, 62 and 109. The cue count starts at 156.
    invalidUnit("w.vap", vap(1, [](Bytes& i) { word(i, 35, 512); }), "VAP1 IMA range");
    invalidUnit("w.vap", vap(1, [](Bytes& i) { word(i, 160, 3); }), "VAP1 cue reference");
    invalidUnit("w.vap", vap(1, [](Bytes& i) {
        word(i, 156, 4);
        i.resize(176);
    }), "VAP1 cue count");
    invalidUnit("w.vap", vap(1, [](Bytes& i) { i.push_back(0); }), "VAP1 trailing index");
    invalidUnit("w.vap", vap(1, [](Bytes& i) { word(i, 62, 260); }), "overlap or invalid unit range");
    invalidUnit("w.vap", vap(1, [](Bytes& i) {
        word(i, 113, 260);
        word(i, 129, 512);
    }), "overlap or invalid unit range");
}

TEST(mpk2_vap_signed_payload_limit) {
    auto data = vap(1);
    auto parse = [&](uint32_t payload) {
        word(data, 8, payload);
        Layout layout(".vap", 20ull + u32(&data[4]) + payload, [&](uint64_t at, uint8_t* out, size_t n) {
            std::memcpy(out, &data.at(size_t(at)), n);
        });
    };
    parse(INT32_MAX);
    CHECK(failsWith("VAP1 header", [&] { parse(uint32_t(INT32_MAX) + 1); }));
}
// Deliberately scrambled draw and mip order, non-zero gaps and tails.
Bytes sceneFixture() {
    Bytes b(224);
    std::memcpy(b.data(), "VSC1", 4);
    word(b, 4, (96 << 16) | 3);
    word(b, 12, 2);
    word(b, 16, 6);
    word(b, 20, 2);
    word(b, 56, 96);
    word(b, 60, 144);
    word(b, 64, 156);
    for (unsigned i : {68, 72, 88, 92}) word(b, i, 220);
    word(b, 76, 224);
    word(b, 156, 3);
    word(b, 164, 1);
    for (unsigned i : {156, 188}) {
        word(b, i + 4, 3);
        word(b, i + 12, 1);
    }
    b[96] = b[120] = 0xff;
    return b;
}
Bytes lodFixture() {
    Bytes b(56 + 5 + 4 + 72 + 65538);
    std::memcpy(b.data(), "VSL2", 4);
    word(b, 4, 2);
    for (unsigned i : {40, 44, 48, 56}) word(b, i, 1);
    word(b, 52, 32769);
    b[60] = 'A';
    b.back() = 0xff;
    return b;
}
Bytes levelFixture() {
    Bytes b(350);
    std::memcpy(b.data(), "VLP3", 4);
    word(b, 4, uint32_t(b.size()));
    word(b, 28, 1);
    word(b, 32, 1);
    word(b, 264, 1);
    word(b, 148, 24);
    word(b, 152, 306);
    word(b, 160, 6);
    word(b, 172, 7);
    word(b, 176, 330);
    word(b, 184, 6);
    word(b, 188, 300);
    word(b, 192, 1);
    word(b, 200, 1);
    word(b, 228, 12);
    word(b, 232, 338);
    b[337] = 0xff;
    return b;
}
Bytes textureFixture() {
    Bytes b(87, 0xff);
    std::fill_n(b.begin(), 56, 0);
    std::memcpy(b.data(), "VTX1", 4);
    b[4] = 1;
    b[6] = 8;
    b[12] = 2;
    word(b, 24, 68);
    word(b, 28, 16);
    word(b, 32, 0x20002);
    word(b, 40, 60);
    word(b, 44, 4);
    word(b, 48, 0x10001);
    b[68] = 0;
    return b;
}
void graphicsCase(const char* ext, Bytes b, std::vector<uint32_t> lengths, size_t tag) {
    Fixture t;
    write(t.root / ("a" + std::string(ext)), b);
    b[tag] ^= 0x5a;
    write(t.root / ("b" + std::string(ext)), b);
    t.options.transpose = true;
    pack(t.archive, t.options);
    auto stats = verify(t.archive, t.options);
    CHECK(stats.refs == lengths.size() * 2 && stats.extents <= lengths.size() + 1);
    auto a = read(t.archive);
    CHECK(u64(&a[56]) == typedBlocks);
    size_t r = size_t(u64(&a[24])) + 2 * fileSize;
    uint64_t start = 0;
    for (auto n : lengths) {
        CHECK(u64(&a.at(r)) == start && u32(&a.at(r + 12)) == n);
        start += n;
        r += refSize;
    }
    // A legacy directory must not accept typed sub-block boundaries.
    put64(&a[56], 0);
    seal(a);
    write(t.archive, a);
    CHECK(rejects([&] { verify(t.archive); }));
}
TEST(mpk2_scene_ranges) {
    graphicsCase(".vsc", sceneFixture(), {96, 24, 24, 6, 6, 64, 4}, 8);
    for (auto i : {156, 164, 160, 168}) {
        auto b = sceneFixture();
        word(b, i, 0);
        Fixture t;
        write(t.root / "bad.vsc", b);
        CHECK(rejects([&] { pack(t.archive, t.options); }));
    }
}
TEST(mpk2_whole_scene_mixed_archive) {
    Fixture t;
    t.options.splitVsc = false;
    t.options.transpose = true;
    write(t.root / "map.vsc", sceneFixture());
    write(t.root / "map.vsl", lodFixture());
    pack(t.archive, t.options);
    CHECK_EQ(verify(t.archive).refs, 6u);
    CHECK_EQ(verify(t.archive, t.options).files, 2u);
    auto b = sceneFixture();
    word(b, 156, 0);
    write(t.root / "map.vsc", b);
    fs::remove(t.archive);
    CHECK(rejects([&] { pack(t.archive, t.options); }));
}

TEST(mpk2_lod_ranges) {
    graphicsCase(".vsl", lodFixture(), {61, 4, 72, 65536, 2}, 8);
    auto b = lodFixture();
    word(b, 52, UINT32_MAX);
    invalidUnit("bad.vsl", b, "block range");
}
TEST(mpk2_level_ranges) {
    graphicsCase(".vlp", levelFixture(), {300, 6, 24, 7, 1, 12}, 40);
    auto b = levelFixture();
    word(b, 232, 329);
    invalidUnit("bad.vlp", b, "overlap or missing range");
}
TEST(mpk2_texture_ranges) {
    graphicsCase(".vtex", textureFixture(), {56, 4, 4, 4, 16, 3}, 7);
    auto b = textureFixture();
    word(b, 24, 61);
    invalidUnit("bad.vtx", b, "overlap or missing range");
}
TEST(mpk2_unknown_scene_fallback) {
    Fixture t;
    auto b = sceneFixture();
    b[4] = 4;
    b.resize(blockSize + 1);
    write(t.root / "unknown.vsc", b);
    pack(t.archive, t.options);
    CHECK(verify(t.archive, t.options).refs == 2);
    CHECK(u64(read(t.archive).data() + 56) == 0);
}
TEST(mpk2_transpose_inverse) {
    auto decoder = std::make_unique<BlockDecoder>();
    for (auto k : {S2, S4, S24}) {
        unsigned step = k == S2 ? 2 : k == S4 ? 4 : 24;
        for (unsigned raw : {step - 1, step, step + 1, 2 * step - 1, 2 * step}) {
            Bytes src(raw, 0x41), data, out(blockSize);
            CHECK(amr::lz4_block_encode(src.data(), raw, &data));
            const auto stored = uint32_t(data.size());
            data.resize(blockSize);
            auto* decoded = decoder->decode(k, data.data(), stored, out.data(), raw);
            CHECK(bool(decoded) == validCodec(typedBlocks, k, raw, stored));
            if (decoded) CHECK(!std::memcmp(src.data(), decoded, raw));
        }
        for (auto seed : {719, 22489, 90139}) {
            std::mt19937 rng(seed);
            for (unsigned tail = 0; tail < step; ++tail) {
                unsigned words = (blockSize - tail) / step;
                Bytes b(words * step + tail), planar(b.size()), data, out(blockSize);
                for (unsigned i = 0; i < words; ++i) {
                    b[i * step] = uint8_t(rng());
                    b[i * step + 1] = 0xff;
                }
                std::fill(b.end() - tail, b.end(), 0xab);
                size_t at = 0;
                for (unsigned j = 0; j < step; ++j)
                    for (unsigned i = 0; i < words; ++i)
                        planar[at++] = b[i * step + j];
                std::copy(b.end() - tail, b.end(), planar.begin() + at);
                CHECK(amr::lz4_block_encode(planar.data(), planar.size(), &data));
                auto len = uint32_t(data.size());
                data.resize(blockSize);
                auto* decoded = decoder->decode(k, data.data(), len, out.data(), uint32_t(b.size()));
                CHECK(decoded && !std::memcmp(decoded, b.data(), b.size()));
            }
        }
    }
}
TEST(mpk2_cold_frame) {
    // Single RLE block. Explicit 1 KiB window, content size 1024.
    Bytes b{0x28, 0xb5, 0x2f, 0xfd, 0x40, 0, 0, 3, 3, 0x20, 0, 0xff};
    CHECK(validColdFrame(b.data(), 12, 1024));
    CHECK(!validColdFrame(b.data(), 12, 1023));
    CHECK(!validColdFrame(b.data(), 11, 1024));
    b[5] = 0x30; // 64 KiB
    CHECK(validColdFrame(b.data(), 12, 1024));
    for (auto window : {0x31, 0x38, 0xff}) {
        b[5] = uint8_t(window);
        CHECK(!validColdFrame(b.data(), 12, 1024));
    }
    Bytes dict{0x28, 0xb5, 0x2f, 0xfd, 0x41, 0, 1, 0, 3, 3, 0x20, 0, 0xff};
    CHECK(!validColdFrame(dict.data(), 13, 1024));
    Bytes skip{0x50, 0x2a, 0x4d, 0x18, 1, 0, 0, 0, 0};
    CHECK(!validColdFrame(skip.data(), 9, 1));
    CHECK(!validCodec(0, S24, 1024, 12));
    CHECK(!validCodec(typedBlocks, Zstd, 1024, 12));
    b[5] = 0x48;
    CHECK(!validColdFrame(b.data(), 12, 1024));
    b[5] = 0;
    b.push_back(1);
    CHECK(!validColdFrame(b.data(), 13, 1024));
    CHECK(!validCodec(typedBlocks, Zstd, 1024, 12));
    CHECK(!validCodec(coldFrames, Zstd, 65537, 12));
    CHECK(!validCodec(0, Wave, 1024, 12));
    CHECK(!validCodec(typedBlocks, S2, 100, 96));
}
TEST(mpk2_cold_policy) {
    Fixture t;
    auto bank = vap(2);
    write(t.root / "stream.vap", bank);
    write(t.root / "cold.ini", Bytes(65536, 0xfe));
    write(t.root / "hot.bin", Bytes(65536, 0xfe));
    t.options.zstdCold = true;
    CHECK(rejects([&] { pack(t.archive, t.options); }));
    t.options.partition = Common;
    t.options.transpose = true;
    pack(t.archive, t.options);
    auto stats = verify(t.archive, t.options);
    CHECK(stats.units[Zstd] == 1 && stats.units[Wave] == 2 && stats.aliases == 0);
    auto b = read(t.archive);
    word(b, header::partition, Chapter);
    seal(b);
    write(t.archive, b);
    CHECK(rejects([&] { verify(t.archive); }));
}
} // namespace
