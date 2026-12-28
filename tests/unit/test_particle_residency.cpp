#include "vita/particle_residency.h"
#include "test.h"

#include <vector>

using namespace amr::vita;

namespace {
struct Load {
    size_t video, phy;
    size_t scans = 0, reads = 0, allocations = 0, end = 0;

    ParticleResidency run(const std::vector<size_t>& sizes, size_t bad = 0) {
        return preload_particle_textures(sizes,
            [&](size_t bytes) { ++scans; return bytes; },
            [&](size_t bytes, bool contiguous) {
                ++allocations;
                CHECK_EQ(scans, sizes.size());
                CHECK_EQ(bytes % particle_page_bytes, size_t(0));
                CHECK(bytes && bytes <= particle_arena_limit);
                return bytes <= (contiguous ? phy : video);
            },
            [&](size_t bytes, size_t offset, size_t available) -> size_t {
                CHECK_EQ(offset, end);
                if (!bytes || bytes > available) return 0;
                ++reads;
                if (bytes == bad) return 0;
                end += bytes;
                return bytes;
            });
    }
};
}

TEST(particle_residency_exact_budget_and_preload) {
    // Measured totals, synthetic splits. A fixed 4 MiB reservation fails
    // with only four pages left after the level.
    for (const auto& sample : std::vector<std::vector<size_t>>{
            {13, 852224, 4}, {32, 2108176, 9}, {22, 1414352, 6}}) {
        std::vector<size_t> files(sample[0], 65536);
        files.back() = sample[1] - (files.size()-1)*65536;
        const size_t arena = sample[2]*particle_page_bytes;
        Load load{arena, 0};
        const auto result = load.run(files);
        CHECK_EQ(result.reserved, arena);
        CHECK_EQ(result.requested, sample[1]);
        CHECK_EQ(result.used, sample[1]);
        CHECK_EQ(result.loaded, files.size());
        CHECK_EQ(load.reads, files.size());
        CHECK_EQ(load.allocations, size_t(1));
        CHECK(!result.contiguous);
    }
}

TEST(particle_residency_fallback_and_exhaustion) {
    constexpr size_t page = particle_page_bytes;
    Load phy{page, 2*page};
    auto result = phy.run({page, 16});
    CHECK(result.contiguous);
    CHECK_EQ(result.reserved, 2*page);
    CHECK_EQ(result.loaded, size_t(2));
    CHECK_EQ(phy.allocations, size_t(2));
    Load small{page, 0};
    result = small.run({0, page+16, 1232, page-16, 16}, 1232);
    CHECK_EQ(result.reserved, page);
    CHECK_EQ(result.used, page);
    CHECK_EQ(result.loaded, size_t(2));
    CHECK_EQ(small.reads, size_t(3));
    Load refused{0, 0};
    result = refused.run({page, page});
    CHECK_EQ(result.reserved, size_t(0));
    CHECK_EQ(refused.allocations, size_t(4));
    CHECK_EQ(refused.reads, size_t(0));
    Load empty{page, page};
    CHECK_EQ(empty.run({}).loaded, size_t(0));
    CHECK_EQ(empty.run({0, 0}).loaded, size_t(0));
    CHECK_EQ(empty.allocations, size_t(0));
}

TEST(particle_residency_large_chains_do_not_wrap_or_starve_small_ones) {
    Load load{particle_arena_limit, 0};
    const auto result = load.run({0xfffffff0u, 32, particle_arena_limit-32, 16});
    CHECK_EQ(result.requested, 0x100000000ull+particle_arena_limit);
    CHECK_EQ(result.used, particle_arena_limit);
    CHECK_EQ(result.loaded, size_t(2));
}
