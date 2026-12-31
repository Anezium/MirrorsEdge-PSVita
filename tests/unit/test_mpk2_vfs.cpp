#include "test.h"
#include "../../tools/mpk2.h"
#include "core/vfs.h"
#include "vita/me_chapter_mount.h"
#include <algorithm>
#include <chrono>
#include <cerrno>
#include <cstring>
#include <fstream>
#include <random>
#include <cstdlib>
#include <set>
#include <thread>

namespace {
using namespace amr::mpk2;
using namespace amr::vfs;
using Bytes = std::vector<uint8_t>;

void save(const fs::path& path, const Bytes& b) {
    std::ofstream out(path, std::ios::binary);
    if (!b.empty()) out.write(reinterpret_cast<const char*>(b.data()), b.size());
    CHECK(out.good());
}

struct Fixture {
    fs::path dir = fs::temp_directory_path() /
                   ("vfs-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::path src = dir / "src", root = dir / "view", archive = dir / "common.mpk2";
    std::vector<std::string> mounted;
    Fixture() {
        fs::create_directories(src);
        fs::create_directories(root);
    }
    bool mount(const fs::path& path) {
        mounted.push_back(path.string());
        return mount_pack(path.string(), root.string());
    }
    std::string name(const std::string& path) const { return (root / path).string(); }
    ~Fixture() {
        for (auto& path : mounted)
            unmount_pack(path);
        fs::remove_all(dir);
    }
};

TEST(mpk2_vfs_automatic_mount_lifetime) {
    Fixture t;
    const auto root = t.root.generic_string();
    fs::create_directory(t.root / "sp00");
    auto make = [&](const char* archive, const char* name, Partition partition) {
        save(t.src / name, Bytes(10, 4));
        pack(t.root / archive, {t.src, {}, partition});
        fs::remove(t.src / name);
    };
    auto next_fd = [&]() {
        FILE* file = std::fopen((t.dir / "probe").string().c_str(), "wb");
        if (!file) throw std::runtime_error("descriptor probe");
        const int fd = fileno(file);
        std::fclose(file);
        return fd;
    };
    const int initial = next_fd();
    int peak = initial;
    make("common.mpk2", "base", Common);
    make("lang.mpk2", "voice", Language);
    make("sp02.mpk2", "chapter", Chapter);
    try {
        amr::vita::BaseMount missing(root);
        CHECK(false);
    } catch (const std::runtime_error&) {}
    CHECK(!exists(root + "/base"));
    make("sp00/graphics.mpk2", "scene", Chapter);
    for (unsigned i = 0; i < 32; ++i) {
        amr::vita::BaseMount mounted(root);
        CHECK(exists(root + "/base") && exists(root + "/voice") && exists(root + "/sp00/scene"));
        {
            amr::vita::ChapterMount chapter(root, amr::MeChapter::SP02);
            CHECK(exists(root + "/sp02/chapter"));
            peak = std::max(peak, next_fd());
        }
        CHECK(!exists(root + "/sp02/chapter"));
    }
    CHECK(!exists(root + "/base"));
    const int after = next_fd();
    std::printf("mount fds initial=%d peak=%d after=%d cycles=32\n", initial, peak, after);
    CHECK(peak > initial && peak - initial <= 8 && after == initial);
    save(t.root / "loose_files.flag", {});
    amr::vita::BaseMount loose(root);
    CHECK(!exists(root + "/base"));
}

TEST(mpk2_vfs_card_error_masks_older_archive) {
    Fixture t;
    save(t.src / "same", Bytes(10, 1));
    pack(t.archive, {t.src, {}});
    auto newer = t.dir / "new.mpk2";
    save(t.src / "same", Bytes(64, 2));
    pack(newer, {t.src, {}});
    CHECK(t.mount(t.archive) && t.mount(newer));
    // The mount scan does not prime the directory LRU.
    fs::resize_file(newer, headerSize);
    uint64_t size = 123;
    auto path = t.name("same");
    CHECK(!stat_size(path, &size) && size == 123);
    CHECK(!exists(path) && errno == EIO);
    errno = 0;
    std::vector<std::string> listing;
    CHECK(!list_dir(t.root.generic_string(), &listing) && errno == EIO);
    std::string error;
    CHECK(!File::open(path, &error) && error.find("MPK2") != std::string::npos);
    CHECK(!input(path));
    FILE* fp = open_stdio(path);
    CHECK(!fp);
    if (fp) std::fclose(fp);
    unmount_pack(newer.string());
    CHECK(stat_size(path, &size) && size == 10);
}

// Compare the mounted view with a separate source tree. No source path is
// visible below the mount root. The same check runs on a private cook when
// the three ME_MPK2_* inputs are supplied.
TEST(mpk2_vfs_source_parity) {
    Fixture t;
    fs::path source = t.src, archive = t.archive;
    std::vector<std::string> paths;
    const auto* dir = std::getenv("ME_MPK2_ROOT");
    const auto* list = std::getenv("ME_MPK2_LIST");
    const auto* packPath = std::getenv("ME_MPK2_ARCHIVE");
    if (dir || list || packPath) {
        CHECK(dir && list && packPath);
        if (!dir || !list || !packPath) return;
        source = dir;
        archive = packPath;
        std::ifstream in(list);
        std::string line;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            paths.push_back(line);
        }
        CHECK(in.eof() && !paths.empty());
    } else {
        paths = {"Data/one", "Data/Sub/two"};
        fs::create_directories(source / "Data/Sub");
        save(source / paths[0], Bytes(127, 0x55));
        save(source / paths[1], Bytes(200071, 0x71));
        pack(archive, {source, {}, Common, true});
    }
    const bool mounted = t.mount(archive);
    CHECK(mounted);
    if (!mounted) return;
    std::mt19937 rng(907119);
    std::map<std::string, std::set<std::string>> dirs;
    Bytes fragment(100000), original(100000);
    uint64_t compared = 0, pieces = 0, alcReads = 0, alcRefs = 0;
    for (const auto& rel : paths) {
        for (fs::path child(rel); !child.empty() && child.has_relative_path(); child = child.parent_path())
            dirs[child.parent_path().generic_string()].insert(child.filename().string());
        const auto src = source / rel;
        auto name = t.name(rel);
        auto f = File::open(name);
        uint64_t n = 0;
        CHECK(f && exists(name) && stat_size(name, &n) && n == f->size() && n == fs::file_size(src));
        if (!f || n != f->size() || n > SIZE_MAX) return;
        Bytes full(static_cast<size_t>(n));
        const auto reads = mpk2_physical_reads(), refs = mpk2_logical_extents();
        CHECK(f->read(full.data(), full.size()) == full.size());
        if (src.extension() == ".vsc")
            std::printf("VSC %s refs=%llu reads=%llu\n", rel.c_str(),
                        (unsigned long long)(mpk2_logical_extents() - refs),
                        (unsigned long long)(mpk2_physical_reads() - reads));
        if (src.extension() == ".alc") {
            alcReads += mpk2_physical_reads() - reads;
            alcRefs += mpk2_logical_extents() - refs;
        }
        std::ifstream in(src, std::ios::binary);
        amr::Sha256 expected, sequential, fragmented;
        sequential.update(full.data(), full.size());
        for (size_t at = 0; at < full.size();) {
            const size_t want = 1 + rng() % fragment.size();
            const auto part = want < full.size() - at ? want : full.size() - at;
            if (!in.read(reinterpret_cast<char*>(original.data()), part) ||
                !f->read_at(at, fragment.data(), part) ||
                std::memcmp(original.data(), fragment.data(), part) ||
                std::memcmp(original.data(), full.data() + at, part)) {
                std::printf("mismatch %s at %llu\n", rel.c_str(), (unsigned long long)at);
                CHECK(false);
                return;
            }
            expected.update(original.data(), part);
            fragmented.update(fragment.data(), part);
            at += part;
            ++pieces;
        }
        CHECK(expected.digest() == sequential.digest() && expected.digest() == fragmented.digest());
        compared += n;
    }
    for (const auto& dirNames : dirs) {
        std::vector<std::string> names;
        CHECK(list_dir(t.name(dirNames.first), &names));
        CHECK(std::set<std::string>(names.begin(), names.end()) == dirNames.second);
    }
    std::printf("files=%u bytes=%llu dirs=%u fragments=%llu ALC refs=%llu reads=%llu\n",
                unsigned(paths.size()), (unsigned long long)compared, unsigned(dirs.size()),
                (unsigned long long)pieces, (unsigned long long)alcRefs, (unsigned long long)alcReads);
}

void seal(Bytes& b) {
    const auto dir = size_t(u64(b.data() + header::directory));
    put32(b.data() + header::indexCrc, crc32(b.data() + dir, b.size() - dir));
    put32(b.data() + header::crc, 0);
    put32(b.data() + header::crc, crc32(b.data(), headerSize));
}

struct Image {
    Bytes store = Bytes(headerSize), paths, links, units;
    uint64_t sum = 0;
    uint32_t add(Kind kind, uint32_t size, uint8_t tag) {
        const auto old = units.size();
        units.resize(old + extentSize);
        auto* e = units.data() + old;
        put64(e, store.size());
        put32(e + extent::bytes, size);
        put32(e + extent::stored, size);
        put32(e + extent::kind, kind);
        store.insert(store.end(), size, tag);
        put32(e + extent::crc, crc32(store.data() + store.size() - size, size));
        store.resize((store.size() + 15) & ~size_t(15));
        return uint32_t(old / extentSize);
    }
    void entry(const std::string& name, const std::vector<uint32_t>& ids) {
        const auto old = paths.size();
        paths.resize(old + fileSize);
        auto* f = paths.data() + old;
        std::memcpy(f, name.c_str(), name.size());
        put32(f + file::first, uint32_t(links.size() / refSize));
        put32(f + file::count, uint32_t(ids.size()));
        uint64_t at = 0;
        for (auto id : ids) {
            const auto length = u32(units.data() + id * extentSize + extent::bytes);
            links.resize(links.size() + refSize);
            auto* r = links.data() + links.size() - refSize;
            put64(r, at);
            put32(r + ref::id, id);
            put32(r + ref::bytes, length);
            at += length;
        }
        put64(f + file::bytes, at);
        sum += at;
    }
    Bytes finish() {
        auto b = store;
        for (auto* table : {&paths, &links, &units})
            b.insert(b.end(), table->begin(), table->end());
        auto* h = b.data();
        std::memcpy(h, "MPK2", 4);
        put32(h + header::revision, 2);
        put32(h + header::files, uint32_t(paths.size() / fileSize));
        put32(h + header::refs, uint32_t(links.size() / refSize));
        put32(h + header::extents, uint32_t(units.size() / extentSize));
        put64(h + header::directory, store.size());
        put64(h + header::bytes, b.size());
        put64(h + header::logical, sum);
        seal(b);
        return b;
    }
};

std::string numbered(unsigned i) { return "Data/Item" + std::to_string(10000 + i); }

TEST(mpk2_vfs_legacy_graphics) {
    // Pre-extension v2 treats even recognized graphics as ordinary blocks.
    Fixture t;
    Image image;
    image.entry("old.vsc", {image.add(Raw, 96, 0)});
    auto b = image.finish();
    std::memcpy(&b[64], "VSC1", 4);
    put32(&b[68], (96 << 16) | 3);
    const auto d = size_t(u64(&b[24]));
    amr::Sha256 hash;
    hash.update(&b[64], 96);
    std::memcpy(&b[d + file::sha], hash.digest().data(), 32);
    put32(&b[d + fileSize + refSize + extent::crc], crc32(&b[64], 96));
    seal(b);
    save(t.archive, b);
    try {
        CHECK(verify(t.archive).files == 1);
    } catch (const std::exception& e) {
        std::printf("legacy archive rejected: %s\n", e.what());
        CHECK(false);
    }
    CHECK(t.mount(t.archive));
    auto f = File::open(t.name("old.vsc"));
    Bytes got(96);
    CHECK(f && f->read_at(0, got.data(), got.size()) && !std::memcmp(&b[64], got.data(), 96));
}

TEST(mpk2_vfs_extended_codecs) {
    Fixture t;
    Bytes tex(40 + blockSize * 2 + 119);
    std::memcpy(tex.data(), "VTX1", 4);
    tex[4] = tex[12] = 1;
    tex[6] = 8;
    put32(&tex[24], 40);
    put32(&tex[28], uint32_t(tex.size() - 40));
    put32(&tex[32], 0x10001);
    std::mt19937 rng(719153);
    for (size_t i = 40; i < tex.size(); ++i)
        tex[i] = i % 4 < 2 ? uint8_t(rng()) : i % 4 == 2 ? 0 : 0xff;
    save(t.src / "light.vtex", tex);
    Bytes table(2 * blockSize + 11, 0x31);
    save(t.src / "menu.meup", table);
    Options options{t.src, {}, Common, true};
    options.transpose = options.zstdCold = true;
    pack(t.archive, options);
    auto stats = verify(t.archive, options);
    CHECK(stats.units[S4] >= 2 && stats.units[Zstd] == 2);
    CHECK(t.mount(t.archive));
    for (auto name : {"light.vtex", "menu.meup"}) {
        const auto& expected = name[0] == 'l' ? tex : table;
        auto file = File::open(t.name(name));
        std::string path;
        uint64_t base;
        CHECK(file && !file->physical_slice(50, 1, &path, &base));
        if (!file) return;
        Bytes got(expected.size());
        CHECK(file->read_at(0, got.data(), got.size()) && got == expected);
        for (unsigned j = 0; j < 80; ++j) {
            unsigned off = rng() % blockSize;
            CHECK(file->read_at(off, got.data(), blockSize) &&
                  !std::memcmp(got.data(), expected.data() + off, blockSize));
        }
    }
    std::ifstream in(t.archive, std::ios::binary);
    Bytes b(std::istreambuf_iterator<char>(in), {});
    const auto dir = size_t(u64(&b[24]));
    const auto ext = dir + stats.files * fileSize + stats.refs * refSize;
    for (size_t i = 0; i < stats.extents; ++i) {
        const auto row = ext + extentSize * i;
        if (u32(&b[row + extent::kind]) != Zstd) continue;
        // A bad frame with repaired stored CRC must never read through
        // to the previously mounted, valid version, including on retry.
        b[size_t(u64(&b[row]))] ^= 1;
        put32(&b[row + extent::crc], crc32(&b[size_t(u64(&b[row]))], u32(&b[row + extent::stored])));
        seal(b);
        auto bad = t.dir / "broken";
        save(bad, b);
        CHECK(t.mount(bad));
        auto f = File::open(t.name("menu.meup"));
        uint8_t byte = 0;
        CHECK(f && !f->read_at(0, &byte, 1) && errno == EIO && !f->read_at(0, &byte, 1));
        break;
    }
}

TEST(mpk2_vfs_compressed_run) {
    Fixture t;
    Bytes src(19 * blockSize);
    for (unsigned i = 0; i < src.size(); ++i) src[i] = uint8_t(i / blockSize);
    save(t.src / "run", src);
    pack(t.archive, {t.src, {}, Common, true});
    CHECK(t.mount(t.archive));
    auto file = File::open(t.name("run"));
    Bytes got(src.size());
    const auto before = mpk2_physical_reads();
    CHECK(file && file->read_at(0, got.data(), got.size()) && got == src);
    CHECK_EQ(mpk2_physical_reads() - before, 2u);
    CHECK(file && file->read_at(5, got.data(), got.size() - 9));
    CHECK(!std::memcmp(src.data() + 5, got.data(), got.size() - 9));
}

TEST(mpk2_vfs_run_invalidates_decoded_block) {
    Fixture t;
    Bytes src(3 * blockSize);
    for (unsigned i = 0; i < src.size(); ++i) src[i] = uint8_t(7 + i / blockSize);
    save(t.src / "run", src);
    pack(t.archive, {t.src, {}, Common, true});
    CHECK(t.mount(t.archive));
    auto f = File::open(t.name("run"));
    Bytes got(2 * blockSize);
    CHECK(f && f->read_at(0, got.data(), 1) && got[0] == 7);
    CHECK(f && f->read_at(blockSize, got.data(), got.size()));
    const auto before = mpk2_physical_reads();
    CHECK(f && f->read_at(0, got.data(), 1) && got[0] == 7);
    CHECK_EQ(mpk2_physical_reads() - before, 1u);
}

TEST(mpk2_vfs_run_crc_and_gap) {
    Fixture t;
    Bytes src(3 * blockSize);
    for (unsigned i = 0; i < src.size(); ++i) src[i] = uint8_t(i / blockSize);
    save(t.src / "run", src);
    pack(t.archive, {t.src, {}, Common, true});
    std::ifstream input(t.archive, std::ios::binary);
    Bytes image(std::istreambuf_iterator<char>(input), {});
    const auto refs = size_t(u64(image.data() + header::directory)) + fileSize;
    const auto extents = refs + 3 * refSize;
    // Bad CRC on block two, valid compressed frame and sealed directory.
    Bytes bad = image;
    bad[extents + extentSize + extent::crc] ^= 1;
    seal(bad);
    save(t.dir / "bad", bad);
    CHECK(t.mount(t.dir / "bad"));
    auto f = File::open(t.name("run"));
    Bytes got(2 * blockSize);
    CHECK(f && !f->read_at(0, got.data(), got.size()) && errno == EIO);
    // Reference the third extent in place of the second, skipping one frame.
    put32(image.data() + refs + refSize + ref::id, 2);
    seal(image);
    save(t.dir / "gap", image);
    CHECK(t.mount(t.dir / "gap"));
    f = File::open(t.name("run"));
    const auto before = mpk2_physical_reads();
    CHECK(f && f->read_at(0, got.data(), got.size()));
    CHECK(got.front() == 0 && got.back() == 2);
    CHECK_EQ(mpk2_physical_reads() - before, 2u);
}

TEST(mpk2_vfs_hot_file_refuses_cold_frame) {
    Fixture t;
    save(t.src / "a.ini", Bytes(blockSize, 0x55));
    Options options{t.src, {}, Common, true};
    options.zstdCold = true;
    pack(t.archive, options);
    CHECK_EQ(verify(t.archive).units[Zstd], 1u);
    std::ifstream in(t.archive, std::ios::binary);
    Bytes b(std::istreambuf_iterator<char>(in), {});
    std::memcpy(&b[size_t(u64(&b[24]))], "a.bin", 5);
    seal(b);
    auto bad = t.dir / "hot";
    save(bad, b);
    CHECK(t.mount(bad));
    auto f = File::open(t.name("a.bin"));
    uint8_t byte = 0;
    CHECK(f && !f->read_at(0, &byte, 1) && errno == EIO);
}

TEST(mpk2_vfs_cache_invalidation) {
    Fixture t;
    Bytes data(4 * blockSize, 0x3c);
    std::mt19937 rng(4831);
    for (size_t i = blockSize; i < 3 * blockSize; ++i) data[i] = uint8_t(rng());
    save(t.src / "data", data);
    pack(t.archive, {t.src, {}, Common, true});
    std::ifstream in(t.archive, std::ios::binary);
    Bytes b(std::istreambuf_iterator<char>(in), {});
    const auto ext = size_t(u64(&b[24])) + fileSize + 4 * refSize;
    b[size_t(u64(&b[ext + 3 * extentSize]))] ^= 0x40;
    const auto bad = t.dir / "bad";
    save(bad, b);
    CHECK(t.mount(bad));
    auto f = File::open(t.name("data"));
    Bytes got(2 * blockSize);
    CHECK(f && f->read_at(0, got.data(), 1) && got[0] == 0x3c);
    CHECK(f && f->read_at(blockSize, got.data(), got.size()));
    auto reads = mpk2_physical_reads();
    CHECK(f && f->read_at(0, got.data(), 1) && got[0] == 0x3c);
    CHECK_EQ(mpk2_physical_reads() - reads, 1u);
    CHECK(f && !f->read_at(3 * blockSize, got.data(), 1));
    reads = mpk2_physical_reads();
    CHECK(f && f->read_at(0, got.data(), 1) && got[0] == 0x3c);
    CHECK_EQ(mpk2_physical_reads() - reads, 1u);
}

TEST(mpk2_vfs_rejects_compressed_bank) {
    Fixture t;
    save(t.src / "a.bin", Bytes(1024, 17));
    pack(t.archive, {t.src, {}, Common, true});
    std::ifstream in(t.archive, std::ios::binary);
    Bytes b(std::istreambuf_iterator<char>(in), {});
    auto dir = size_t(u64(&b[24]));
    std::memcpy(&b[dir], "a.vap", 5);
    seal(b);
    auto bad = t.dir / "compressed";
    save(bad, b);
    CHECK(t.mount(bad));
    auto f = File::open(t.name("a.vap"));
    uint8_t byte = 0;
    CHECK(f && !f->read_at(0, &byte, 1));
}

TEST(mpk2_vfs_page_boundaries) {
    Fixture t;
    Image image;
    std::vector<uint32_t> ids;
    for (unsigned i = 0; i < 342; ++i)
        ids.push_back(image.add(Mesh, i ? 16 : 9920, uint8_t(i)));
    image.entry(numbered(0), ids);
    for (unsigned i = 1; i < 60; ++i)
        image.entry(numbered(i), {image.add(Raw, 16, uint8_t(i))});
    CHECK_EQ(image.store.size(), 16384u);
    CHECK(53 * fileSize < 16384 && 54 * fileSize > 16384);
    CHECK_EQ(image.paths.size() + image.links.size() + 253 * extentSize, 32768u - 16);
    save(t.archive, image.finish());
    CHECK(t.mount(t.archive));
    auto file = File::open(t.name(numbered(53)));
    uint8_t c = 0;
    CHECK(file && file->read(&c, 1) == 1 && c == 53);
    auto first = File::open(t.name(numbered(0)));
    CHECK(first && first->read_at(9920 + 252 * 16, &c, 1) && c == 253);
}

TEST(mpk2_vfs_lru) {
    Fixture t;
    Image image;
    for (unsigned i = 0; i < 6000; ++i)
        image.entry(numbered(i), {image.add(Raw, 16, uint8_t(i))});
    save(t.archive, image.finish());
    auto hits = mpk2_page_hits(), misses = mpk2_page_misses();
    CHECK(t.mount(t.archive));
    CHECK_EQ(mpk2_page_misses(), misses);
    CHECK(mpk2_cache_bytes() >= 96 * 16384 && mpk2_cache_bytes() < 2560 * 1024);
    std::vector<std::string> names;
    CHECK(list_dir(t.name("data"), &names) && names.size() == 6000);
    CHECK(mpk2_page_misses() - misses > 96);
    const auto cold = mpk2_page_misses();
    CHECK(exists(t.name(numbered(0))));
    CHECK(mpk2_page_misses() > cold);
    const auto warm = mpk2_page_misses();
    CHECK(exists(t.name(numbered(0))));
    CHECK_EQ(mpk2_page_misses(), warm);
    for (unsigned seed : {229u, 9331u, 41389u}) {
        std::mt19937 rng(seed);
        for (unsigned j = 0; j < 800; ++j) {
            unsigned i = rng() % 6000;
            auto f = File::open(t.name(numbered(i)));
            uint8_t c = 0;
            CHECK(f && f->read_at(15, &c, 1) && c == uint8_t(i));
        }
    }
    CHECK(mpk2_page_hits() > hits);
    std::printf("cache=%llu hits=%llu misses=%llu\n", (unsigned long long)mpk2_cache_bytes(),
                (unsigned long long)(mpk2_page_hits() - hits),
                (unsigned long long)(mpk2_page_misses() - misses));
}

TEST(mpk2_vfs_gather_audio) {
    Fixture t;
    Image image;
    for (unsigned i = 0; i < 4; ++i)
        image.add(Mesh, 32, uint8_t(i + 1));
    image.entry("A.alc", {2, 0, 3, 1});
    auto meta = image.add(Metadata, 13, 9), wave = image.add(Wave, 1000, 7);
    image.entry("Bank.vap", {meta, wave, wave});
    image.entry("Z.amb", {image.add(Amb, 32, 8)});
    save(t.archive, image.finish());
    CHECK(t.mount(t.archive));
    auto f = File::open(t.name("a.ALC")), bank = File::open(t.name("bank.vap")),
         amb = File::open(t.name("z.amb"));
    CHECK(f && bank && amb);
    if (!f || !bank || !amb) return;
    auto before = mpk2_physical_reads(), count = mpk2_logical_extents();
    Bytes out(128), expected;
    for (auto tag : {3, 1, 4, 2})
        expected.insert(expected.end(), 32, uint8_t(tag));
    CHECK(f->read_at(0, out.data(), 128) && out == expected);
    CHECK_EQ(mpk2_physical_reads() - before, 1u);
    CHECK_EQ(mpk2_logical_extents() - count, 4u);
    CHECK(f->read_at(17, out.data(), 101) && !std::memcmp(out.data(), expected.data() + 17, 101));
    std::string path;
    uint64_t base = 0;
    CHECK(!f->backing_slice(&path, &base));
    CHECK(amb->backing_slice(&path, &base) && path == t.archive.string() && base == 1216);
    CHECK(!bank->backing_slice(&path, &base));
    CHECK(bank->physical_slice(13, 1000, &path, &base) && base == 208 && path == t.archive.string());
    CHECK(bank->physical_slice(1014, 999, &path, &base) && base == 209);
    CHECK(!bank->physical_slice(12, 2, &path, &base) && !bank->physical_slice(1012, 2, &path, &base));
    CHECK(!bank->physical_slice(1, UINT64_MAX, &path, &base) && !bank->physical_slice(0, 0, &path, &base));
    const auto pageOps = mpk2_page_hits() + mpk2_page_misses();
    CHECK(!bank->read_at(UINT64_MAX, out.data(), 2));
    CHECK_EQ(mpk2_page_hits() + mpk2_page_misses(), pageOps);
    if (mpk2_page_hits() + mpk2_page_misses() != pageOps) return;
    CHECK(!bank->read_at(1, out.data(), SIZE_MAX));
    CHECK(!bank->read_at(2012, out.data(), 2) && !bank->read_at(0, nullptr, 1));
    CHECK(bank->read_at(2013, nullptr, 0) && !bank->read_at(2014, nullptr, 0));
    std::atomic<bool> ok{true};
    std::thread stream([&] {
        for (int i = 0; i < 300; ++i)
            if (!f->read_at(0, out.data(), 128) || out != expected) ok = false;
    });
    unmount_pack(t.archive.string());
    for (int i = 0; i < 300; ++i) {
        uint8_t buf[47];
        if (!bank->read_at(13 + i, buf, sizeof buf) ||
            !std::all_of(buf, buf + sizeof buf, [](uint8_t v) { return v == 7; }))
            ok = false;
    }
    stream.join();
    CHECK(ok.load() && !exists(t.name("A.alc")));
}

void mpk1(const fs::path& path) {
    Index index;
    index.paths = "sample";
    index.paths.push_back(0);
    auto& h = index.header;
    h.entries = h.payloads = 1;
    h.strings = uint32_t(index.paths.size());
    h.payload_offset = index.data_start();
    h.file_size = h.payload_offset + 3;
    index.entries.push_back({path_hash("sample"), 0, 6, 0, 0, uint32_t(path_hash(""))});
    index.payloads.push_back({h.payload_offset, 3, 3, 0, 0, 0, 0});
    h.crc = index.checksum();
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(&h), sizeof h);
    out.write(reinterpret_cast<const char*>(index.entries.data()), sizeof(MpkEntry));
    out.write(reinterpret_cast<const char*>(index.payloads.data()), sizeof(MpkPayload));
    out.write(index.paths.data(), index.paths.size());
    out.seekp(h.payload_offset);
    out << "old";
}

TEST(mpk2_vfs_mount_priority) {
    Fixture t;
    const auto old = t.dir / "old.mpk", chapter = t.dir / "chapter", lang = t.dir / "lang";
    mpk1(old);
    CHECK(t.mount(old));
    auto sample = t.name("sample");
    CHECK(input(sample).str() == "old");
    const auto rev = config_generation();
    for (auto part : {Common, Chapter, Language}) {
        std::ofstream(t.src / "sample") << part;
        if (part == Language) {
            fs::create_directories(t.src / "Game/Config");
            std::ofstream(t.src / "Game/Config/user.ini") << "lang";
        }
        const auto path = part == Language ? lang : part == Chapter ? chapter : t.archive;
        pack(path, {t.src, {}, part, true});
        CHECK(t.mount(path));
        CHECK(input(sample).str() == std::to_string(part));
    }
    CHECK_EQ(config_generation(), rev + 1);
    CHECK(input(t.name("GAME\\config\\user.ini")).str() == "lang");
    std::vector<std::string> names;
    CHECK(list_dir(t.root.string(), &names) && (names == std::vector<std::string>{"Game", "sample"}));
    std::ofstream(sample) << "loose";
    CHECK(input(sample).str() == "loose");
    fs::remove(sample);
    auto saved = File::open(sample);
    CHECK(t.mount(t.archive) && input(sample).str() == "2");
    unmount_pack(lang.string());
    CHECK_EQ(config_generation(), rev + 2);
    CHECK(input(sample).str() == "1");
    char c = 0;
    CHECK(saved && saved->read(&c, 1) == 1 && c == '2');
    unmount_pack(chapter.string());
    CHECK(input(sample).str() == "0");
    unmount_pack(t.archive.string());
    CHECK(input(sample).str() == "old");
}

TEST(mpk2_vfs_lz4_alias_stdio) {
    Fixture t;
    Bytes b(blockSize * 3 + 33, 17);
    std::mt19937 rng(814);
    for (size_t i = blockSize; i < blockSize * 2; ++i)
        b[i] = uint8_t(rng());
    save(t.src / "one", b);
    save(t.src / "two", b);
    save(t.src / "empty", {});
    pack(t.archive, {t.src, {}, Common, true});
    auto stats = verify(t.archive);
    CHECK(stats.lz4 >= 2 && stats.aliases == 1);
    CHECK(t.mount(t.archive));
    auto empty = File::open(t.name("empty"));
    CHECK(empty && !empty->size() && empty->read_at(0, nullptr, 0) && !empty->seek(1));
    amr::FileVersion version{}, alias{};
    auto f = File::open(t.name("one"));
    CHECK(f && f->version(version) && packed_version(t.name("two"), alias) && version == alias);
    if (!f) return;
    uint64_t off;
    std::string path;
    CHECK(!f->physical_slice(2, 1, &path, &off));
    CHECK(!f->backing_slice(&path, &off));
    CHECK(f->physical_slice(blockSize, blockSize, &path, &off));
    CHECK(!f->physical_slice(blockSize, blockSize + 1, &path, &off));
    Bytes out(b.size());
    auto before = mpk2_physical_reads();
    CHECK(f->read_at(5, out.data(), 1) && out.front() == 17);
    CHECK(f->read_at(12, out.data(), 1) && out.front() == 17);
    CHECK_EQ(mpk2_physical_reads() - before, 1u);
    CHECK(f->seek(7) && f->read_at(0, out.data(), out.size()) && out == b && f->tell() == 7);
    CHECK(f->seek(blockSize - 5) && f->read(out.data(), b.size()) == b.size() - blockSize + 5 &&
          !std::memcmp(out.data(), b.data() + blockSize - 5, b.size() - blockSize + 5));
    auto* stream = open_stdio(t.name("two"));
    CHECK(stream);
    if (stream) {
        CHECK(!std::fseek(stream, blockSize - 9, SEEK_SET));
        CHECK(std::fread(out.data(), 1, 50, stream) == 50 &&
              !std::memcmp(out.data(), b.data() + blockSize - 9, 50));
        CHECK(!std::fclose(stream));
    }
    std::ifstream in(t.archive, std::ios::binary);
    Bytes broken(std::istreambuf_iterator<char>(in), {});
    broken[headerSize + 1] ^= 1;
    const auto bad = t.dir / "bad";
    save(bad, broken);
    CHECK(t.mount(bad));
    auto badFile = File::open(t.name("one"));
    CHECK(badFile && !badFile->read_at(0, out.data(), 1));
}

TEST(mpk2_vfs_long_list_and_large_repeat) {
    Fixture t;
    Image image;
    const auto mesh = image.add(Mesh, 16, 0x33);
    image.entry("many", std::vector<uint32_t>(65537, mesh));
    const auto big = image.add(Wave, 200000, 0x7f);
    image.entry("repeat.vap", {big, big});
    save(t.archive, image.finish());
    CHECK(t.mount(t.archive));
    auto many = File::open(t.name("many")), bank = File::open(t.name("repeat.vap"));
    Bytes out(200123);
    CHECK(many && many->read_at(65536 * 16, out.data(), 16) && out[15] == 0x33);
    auto before = mpk2_physical_reads();
    CHECK(many && many->read_at(0, out.data(), 65 * 16) && out[65 * 16 - 1] == 0x33);
    CHECK_EQ(mpk2_physical_reads() - before, 3u);
    CHECK(bank && bank->read_at(0, out.data(), out.size()));
    CHECK(std::all_of(out.begin(), out.end(), [](uint8_t v) { return v == 0x7f; }));
}

TEST(mpk2_vfs_slot_lifetime) {
    Fixture t;
    Image image;
    image.entry("value", {image.add(Wave, 16, 42)});
    auto b = image.finish();
    for (unsigned i = 0; i < 9; ++i) {
        const auto path = t.dir / std::to_string(i);
        save(path, b);
        CHECK(t.mount(path) == (i < 8));
    }
    auto held = File::open(t.name("value"));
    unmount_pack((t.dir / "7").string());
    CHECK(!t.mount(t.dir / "8"));
    uint8_t byte = 0;
    CHECK(held && held->read(&byte, 1) == 1 && byte == 42);
    held.reset();
    CHECK(t.mount(t.dir / "8"));
}

TEST(mpk2_vfs_invalid) {
    Fixture t;
    Image image;
    image.entry("a", {image.add(Raw, 16, 2)});
    image.entry("b", {image.add(Raw, 16, 3)});
    const auto good = image.finish();
    const auto d = image.store.size(), refAt = d + image.paths.size(), ext = refAt + image.links.size();
    auto reject = [&](Bytes b, bool reseal = true) {
        if (reseal) seal(b);
        save(t.archive, b);
        std::string error;
        CHECK(!mount_pack(t.archive.string(), t.root.string(), &error) && !error.empty());
        CHECK(!exists(t.name("a")));
        unmount_pack(t.archive.string());
        CHECK(fs::remove(t.archive));
    };
    reject(Bytes(63), false);
    auto bad = good;
    bad.pop_back();
    reject(bad, false);
    for (auto at : {size_t(0), size_t(header::revision), size_t(header::crc), d + file::sha}) {
        bad = good;
        bad[at] ^= 1;
        reject(bad, false);
    }
    for (auto at : {size_t(header::revision), size_t(header::partition), size_t(header::reserved),
                    size_t(header::files), size_t(header::bytes), size_t(header::logical), d + file::first,
                    refAt + ref::id, ext + extent::kind, ext + extent::offset, ext + extent::stored,
                    ext + extent::reserved}) {
        bad = good;
        put32(bad.data() + at, UINT32_MAX);
        reject(bad);
    }
    bad = good;
    std::swap(bad[d], bad[d + fileSize]);
    reject(bad);
    bad = good;
    bad[d] = 'B';
    reject(bad);
    bad = good;
    std::memcpy(bad.data() + d, "../x", 4);
    reject(bad);
}

// Valid layout with a single repeated mesh. Only the directory cap rejects it.
TEST(mpk2_vfs_directory_limit) {
    Fixture t;
    const uint32_t count = (maxDirectory - fileSize - extentSize) / refSize + 1;
    Image image;
    image.entry("many", {image.add(Mesh, 16, 1)});
    auto b = image.finish();
    const auto d = image.store.size();
    b.resize(d + fileSize + size_t(count) * refSize + extentSize);
    auto* h = b.data();
    put64(h + header::bytes, b.size());
    put32(h + header::refs, count);
    put64(h + header::logical, 16ull * count);
    put64(h + d + file::bytes, 16ull * count);
    put32(h + d + file::count, count);
    auto* r = h + d + fileSize;
    for (uint32_t i = 0; i < count; ++i, r += refSize) {
        put64(r, 16ull * i);
        put32(r + ref::id, 0);
        put32(r + ref::bytes, 16);
    }
    std::memcpy(r, image.units.data(), extentSize);
    seal(b);
    save(t.archive, b);
    CHECK(!t.mount(t.archive));
}
} // namespace
