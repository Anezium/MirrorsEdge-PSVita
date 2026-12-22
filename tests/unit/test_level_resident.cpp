#include "core/me_campaign.h"
#include "vita/level_resident.h"
#include "test.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <random>

namespace {
using namespace amr::vita;
using namespace amr::vita::levels;

struct Host : Allocator {
    size_t count = 0, bytes[3]{}, physical_limit = 26*MiB;
    bool take(Block& b) override {
        if (b.memory == Memory::Contiguous && bytes[1]+b.reserved() > physical_limit) return false;
        b.base = new uint8_t[b.reserved()];
        ++count;
        bytes[unsigned(b.memory)] += b.reserved();
        return true;
    }
    void give(Block& b) override {
        delete[] b.base;
        bytes[unsigned(b.memory)] -= b.reserved();
        --count;
    }
};

TEST(level_pools_allow_whole_light_pages_in_either_overflow_bank) {
    for (bool phy : {true, false}) {
        Host host;
        {
            Pools pools(host);
            Header h;
            h.capacity[Index] = h.capacity[Texture] = 128;
            h.capacity[Lod] = 16*MiB+4;
            h.capacity[Light] = 4*page_size;
            CHECK(pools.init(h, MiB/2 + page_size, phy, nullptr));
            CHECK(pools.placement(Light, {0, page_size}) == Memory::Video);
            CHECK(pools.placement(Light, {page_size, page_size}) ==
                  (phy ? Memory::Contiguous : Memory::User));
            CHECK(pools.placement(Light, {3*page_size, page_size}) == Memory::User);
            CHECK(host.bytes[0] == MiB/2 + page_size);
            CHECK(host.bytes[1] == (phy ? 24 : 16)*MiB);
            CHECK(host.bytes[2] == (phy ? 4 : 12)*MiB + 4096);
            CHECK(!pools.claim(Light, {page_size - 16, 32}));
        }
        CHECK(!host.count);
        Pools full(host);
        Header h;
        h.capacity[Index] = h.capacity[Texture] = 1;
        CHECK(!full.init(h, MiB/2 - 1, true, nullptr));
        CHECK(!host.count);
    }
}

TEST(level_pools_static_slots_recover_after_random_release) {
    Host host;
    host.physical_limit = 0;
    {
        Pools pools(host);
        Header h;
        for (auto& bytes : h.capacity) bytes = 65536;
        CHECK(pools.init(h, MiB/2, true, nullptr));
        CHECK(pools.placement(Light, {0, 256}) == Memory::User);
        CHECK(pools.placement(Index, {0, 256}) == Memory::Video);
        std::mt19937 rng(732);
        std::vector<Span> spans;
        for (unsigned p = 0; p < 65536; p += 4096) spans.push_back({p, 4096});
        for (unsigned turn = 0; turn < 300; ++turn) {
            for (unsigned i = 0; i < PoolCount; ++i) {
                std::shuffle(spans.begin(), spans.end(), rng);
                for (auto s : spans) CHECK(pools.claim(i, s));
                CHECK(!pools.claim(i, {1, 8192}));
                CHECK(pools.largest(i) == 0);
                std::shuffle(spans.begin(), spans.end(), rng);
                for (auto s : spans) pools.release(i, s);
                CHECK(pools.largest(i) == 65536);
                CHECK(!pools.used(i));
            }
        }
    }
    CHECK(host.count == 0);
}

SceneLodOptions options() {
    SceneLodOptions o;
    o.enabled = o.index16 = o.index_cdram = true;
    o.cull_pixels = 14;
    return o;
}

TEST(level_resident_flight_three_runs_and_continue) {
    const char* path = std::getenv("ME_LEVEL_PACK");
    if (!path) { amrtest::skip("set ME_LEVEL_PACK to the Flight display pack"); return; }
    const auto& spec = *amr::campaign::chapter_for_id("SP01b");
    std::string why;
    Host host;
    Resident display(host);
    if (!display.open(path, 78*MiB, true, options(), nullptr, why)) throw std::runtime_error(why);
    auto& pools = display.pools();
    const auto count = host.count;
    size_t largest[PoolCount];
    for (unsigned p = 0; p < PoolCount; ++p) largest[p] = pools.largest(p);
    size_t retirements = 0;
    auto fence = [&] { ++retirements; };
    auto restore = [&] {
        display.clear(fence);
        CHECK(display.gate().entries().empty());
        CHECK(display.visible().empty());
        for (unsigned p = 0; p < PoolCount; ++p) {
            CHECK(pools.largest(p) == largest[p]);
            CHECK(pools.used(p) == 0);
        }
    };
    auto visit = [&](unsigned current, unsigned next) {
        const auto& visible = spec.zones[current];
        if (!display.update(visible, spec.zones[next], fence, why)) throw std::runtime_error(why);
        const auto& d = display.directory();
        size_t expected = 0;
        for (const auto& l : d.levels)
            if (l.vertices.bytes && std::find(visible.begin(), visible.end(), l.name) != visible.end())
                ++expected;
        CHECK(display.visible().size() == expected);
        for (auto* chunk : display.visible()) {
            CHECK(chunk->published && chunk->complete);
            CHECK(std::find(visible.begin(), visible.end(), d.levels[chunk->level].name) != visible.end());
        }
        SceneData scene;
        std::vector<unsigned> textures;
        display.assemble(scene, textures);
        std::vector<SceneDraw> draws;
        std::vector<float> centers;
        Camera camera{10732,27865,3115,0,0,1.03f,10,1e6f};
        display.select(camera, 960, 960.f/544, 1.45f);
        display.upload(draws, centers);
        CHECK(centers.size() == draws.size()*3);
        for (const auto& draw : draws) {
            CHECK(draw.first_vertex < d.header.capacity[Vertex]/24);
            CHECK(draw.first_index+draw.index_count <= d.header.capacity[Index]/2);
            CHECK(draw.material_index < int(scene.materials.size()));
            CHECK(draw.lightmap_index < int(scene.lightmaps.size()));
            CHECK(draw.binding_index < int(scene.bindings.size()));
        }
        CHECK(host.count == count);
    };
    for (int run = 0; run < 3; ++run) {
        const unsigned route[] = {0,2,3,4,5,6,7,8,8};
        for (size_t i = 0; i < 8; ++i) visit(route[i], route[i+1]);
        restore();
    }
    visit(6,7);
    CHECK(display.pending());
    restore();
    visit(4,4);
    restore();
    visit(1,6);
    restore();
    CHECK(retirements >= 27);
    std::printf("    display reads=%zu fixed blocks=%zu video=%zu contiguous=%zu user=%zu\n",
                display.reads(), count, host.bytes[0], host.bytes[1], host.bytes[2]);
}

TEST(level_resident_short_read_never_publishes) {
    const char* path = std::getenv("ME_LEVEL_PACK");
    if (!path) { amrtest::skip("set ME_LEVEL_PACK to the Flight display pack"); return; }
    namespace fs = std::filesystem;
    const auto file = fs::temp_directory_path() / "level-io-failure.vlp";
    Directory d;
    std::string why;
    if (!d.open(path, why)) throw std::runtime_error(why);
    {
        std::ifstream in(path, std::ios::binary);
        std::ofstream out(file, std::ios::binary);
        std::vector<char> table(sizeof(Header) + d.levels.size()*sizeof(Level) +
                                d.images.size()*sizeof(levels::Image) + d.refs.size()*4);
        in.read(table.data(), table.size());
        out.write(table.data(), table.size());
    }
    fs::resize_file(file, d.header.bytes);
    Host host;
    Resident display(host);
    if (!display.open(file.string(), 78*MiB, true, options(), nullptr, why)) throw std::runtime_error(why);
    fs::resize_file(file, sizeof(Header));
    CHECK(!display.update({d.levels.front().name}, {}, [] {}, why));
    CHECK(!why.empty());
    CHECK(display.visible().empty());
    CHECK(display.gate().entries().empty());
    for (unsigned i = 0; i < PoolCount; ++i) CHECK(display.pools().used(i) == 0);
    fs::remove(file);
}
} // namespace
