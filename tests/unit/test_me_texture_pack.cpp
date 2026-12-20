#include "test.h"
#include "temp_dir.h"
#include "vita/texture_pack.h"

#include <algorithm>
#include <fstream>
#include <random>

using namespace amr::vita;

namespace {
struct Fixture {
    amrtest::TempDir dir{"me-textures-XXXXXX"};
    const std::string path = dir.path + "/textures.vtp";
    const std::vector<std::string> names{"unique.vtex", "chain.vtex", "sky.vtex"};
    TexturePack pack;
    std::vector<uint8_t> data[2];
    std::string why;

    Fixture() {
        pack.names = TexturePack::names_key(names);
        pack.entries = {
            {1, 0, 512 * 512 * 4, 1048640, 512, 512, 8, 1, 0, 0},
            {0, 32, 48, 144, 4, 4, 1, 3, 1, 1},
            {0, 0, 32, 96, 8, 4, 3, 1, 2, 1},
        };
        data[0].assign(80, 11);
        data[1].resize(512 * 512 * 4);
        std::mt19937 random(987);
        for (size_t i = 0; i < TexturePack::kBlockBytes; ++i) data[1][i] = uint8_t(random());
        CHECK(pack.write(path, data, why));
    }

    std::vector<uint8_t> read(size_t offset, size_t size) const {
        std::ifstream input(path, std::ios::binary);
        std::vector<uint8_t> bytes(size);
        input.seekg(offset);
        CHECK(input.read(reinterpret_cast<char*>(bytes.data()), size));
        return bytes;
    }
};
}

TEST(me_texture_pack_standalone_and_prefetched) {
    Fixture fx;
    TexturePack pack;
    CHECK(pack.open(fx.path, fx.why));
    CHECK(pack.matches(fx.names));
    CHECK(!pack.matches({"chain.vtex", "unique.vtex", "sky.vtex"}));
    CHECK(!pack.matches({"chain.vtex"}));
    if (pack.blocks.size() != 5) { CHECK(false); return; }
    CHECK_EQ(pack.blocks[1].stored, TexturePack::kBlockBytes);
    CHECK(pack.blocks[2].stored < TexturePack::kBlockBytes);
    CHECK_EQ(pack.entries[1].levels, 3u);
    CHECK_EQ(pack.entries[1].offset, 32u);
    for (unsigned i = 0; i < 2; ++i) {
        const auto& span = pack.spans[i];
        const auto& expected = fx.data[i];
        CHECK_EQ(span.identity, TexturePack::key(expected.data(), expected.size()));
        std::vector<uint8_t> out(expected.size() + 16, 0x7d);
        CHECK(!pack.upload(fx.path, i, out.data(), expected.size() - 1, nullptr, 0, fx.why));
        CHECK(pack.upload(fx.path, i, out.data(), expected.size(), nullptr, 0, fx.why));
        CHECK(std::equal(expected.begin(), expected.end(), out.begin()));
        auto prefetched = fx.read(span.offset, span.stored);
        std::fill_n(out.begin(), expected.size(), 0);
        CHECK(pack.upload("", i, out.data(), expected.size(), prefetched.data(), prefetched.size(), fx.why));
        CHECK(std::equal(expected.begin(), expected.end(), out.begin()));
        CHECK(std::all_of(out.end() - 16, out.end(), [](uint8_t b) { return b == 0x7d; }));
        CHECK(!pack.upload("", i, out.data(), out.size(), prefetched.data(), prefetched.size()-1, fx.why));
        prefetched[0] ^= 0x10;
        CHECK(!pack.upload("", i, out.data(), out.size(), prefetched.data(), prefetched.size(), fx.why));
    }
}

TEST(me_texture_pack_rejects_malformed_or_stale_tables) {
    Fixture fx;
    TexturePack pack;
    CHECK(pack.open(fx.path, fx.why));
    const auto full = std::filesystem::file_size(fx.path);
    auto bytes = fx.read(0, full);
    if (bytes.size() < 200) { CHECK(false); return; }
    for (size_t off : {0, 5, 23, 80, 160}) {
        bytes[off] ^= 0x40;
        std::ofstream(fx.path, std::ios::binary).write(reinterpret_cast<char*>(bytes.data()), bytes.size());
        bytes[off] ^= 0x40;
        CHECK(!pack.open(fx.path, fx.why));
        CHECK(pack.entries.empty());
    }
    std::ofstream(fx.path, std::ios::binary).write(reinterpret_cast<char*>(bytes.data()), bytes.size()-1);
    CHECK(!pack.open(fx.path, fx.why));
    auto& t = fx.pack.entries[1];
    t.offset = 16;
    CHECK(!fx.pack.write(fx.path, fx.data, fx.why));  // overlaps another image
    t.offset = 32;
    t.levels = 4;
    CHECK(!fx.pack.write(fx.path, fx.data, fx.why));  // sampler would read past its slot
    t.levels = 3;
    t.swizzled = 0;
    CHECK(!fx.pack.write(fx.path, fx.data, fx.why));
}
