#include <cstdio>
#include <fstream>
#include <iterator>

#include "temp_dir.h"
#include "test.h"
#include "vita/gpu_scenes.h"
#include "vita/gpu_small.h"
#include "vita/surface_effect.h"
using namespace amr::vita;

TEST(gpu_scenes_pace_holds_thirty_and_catches_nothing_up) {
    GpuPace pace;
    CHECK_EQ(pace.wait(1000000), uint64_t(0));
    CHECK_EQ(pace.wait(1010000), uint64_t(23370));
    CHECK_EQ(pace.wait(1033500), uint64_t(33240));  // from when it was due, not from when the wait ended
    CHECK_EQ(pace.wait(1200000), uint64_t(0));      // late: at once
    CHECK_EQ(pace.wait(1201000), uint64_t(32370));  // and the next one is not hurried
}

TEST(gpu_scenes_file_holds_each_frame_once_and_counts_the_lost) {
    const amrtest::TempDir dir("gpu_scenes_XXXXXX");
    const auto path = dir.path + "/run.gpu";
    GpuFrames frames;
    CHECK(!frames.on() && frames.write(path, "E1", "a"));
    CHECK(!std::ifstream(path));  // without the key: no file
    frames.reserve(4);
    GpuFrame f{};
    for (uint32_t i = 1; i <= 3; ++i) f.frame = i, frames.add(f);
    CHECK(frames.write(path, "x/E1.scene", "Office") && frames.write(path, "x/E1.scene", "Office"));
    for (uint32_t i = 4; i <= 9; ++i) f.frame = i, frames.add(f);
    CHECK(frames.write(path, "E2", "b"));
    CHECK_EQ(frames.lost(), uint64_t(2));
    std::ifstream in(path, std::ios::binary);
    const std::string data((std::istreambuf_iterator<char>(in)), {});
    CHECK_EQ(data.size(), 2 * 640 + 7 * sizeof(GpuFrame));
    CHECK(data.substr(24, 8) == "E1.scene");
    CHECK(data.substr(128, 5) == "world");
    CHECK(data.substr(128 + 16 * GpuScene::LightUber240, 14) == "light_uber_240");
    CHECK(data.substr(128 + 16 * GpuScene::Opaque, 6) == "opaque");
    CHECK(data.substr(128 + 16 * GpuScene::Distortion, 10) == "distortion");
    const auto frame = [&](size_t at) { return int(uint8_t(data[at + 8])); };
    const size_t second = 1280 + 3 * sizeof(GpuFrame);
    CHECK_EQ(frame(640), 1);
    CHECK_EQ(frame(second), 6);  // 4 and 5 were written over
    CHECK_EQ(frame(second + 3 * sizeof(GpuFrame)), 9);
}

TEST(gpu_scenes_a_frame_with_too_many_scenes_keeps_the_first_sixteen) {
    CHECK_EQ(GpuFrame::kMost, 16);
    CHECK_EQ(sizeof(GpuFrame), size_t(232));
    CHECK(std::string(GpuScene::name(GpuScene::Small)) == "small" && std::string(GpuScene::name(GpuScene::Mirror)) == "mirror" &&
          std::string(GpuScene::name(GpuScene::Smoke)) == "smoke" && GpuScene::Smoke + 1 == GpuScene::LightUber240);
    CHECK(std::string(GpuScene::name(GpuScene::LightUber240)) == "light_uber_240" && GpuScene::LightUber240 + 1 == GpuScene::Opaque);
    CHECK(std::string(GpuScene::name(GpuScene::Opaque)) == "opaque" && GpuScene::Opaque + 1 == GpuScene::Distortion);
    CHECK(std::string(GpuScene::name(GpuScene::Distortion)) == "distortion" && GpuScene::Distortion + 1 == GpuScene::Count);
    GpuFrame both[2]{};  // the second one is what a write past the first would hit
    auto& f = both[0];
    int ends = 0;
    for (int k = 0; k < 15; ++k) ends += f.add(GpuScene::World, uint32_t(k + 1), false);
    CHECK(!ends && !f.full());
    CHECK(f.add(GpuScene::LightUber240, 16, false) && f.full());  // the watcher stops here, though the frame goes on
    CHECK(f.add(GpuScene::Fog, 17, false) && f.add(GpuScene::Last, 18, true));
    CHECK_EQ(int(f.scenes), 16);
    CHECK_EQ(f.submit[15], 16u);
    CHECK_EQ(int(f.scene[15]), int(GpuScene::LightUber240));
    CHECK_EQ(f.vertex[0], 0u);
    CHECK_EQ(f.made, 1u << GpuScene::World | 1u << GpuScene::LightUber240 | 1u << GpuScene::Fog | 1u << GpuScene::Last);
    CHECK_EQ(both[1].begin, uint64_t(0));
    GpuFrame usual{};
    CHECK(!usual.add(GpuScene::World, 1, false) && usual.add(GpuScene::Last, 2, true) && usual.scenes == 2);
}

TEST(gpu_scenes_only_visible_distortion_with_two_free_scenes_runs) {
    CHECK(!moving_surfaces && !distortion);
    CHECK(!SurfaceEffect::pass(false,true,true,0));
    CHECK(!SurfaceEffect::pass(true,false,true,0));
    CHECK(!SurfaceEffect::pass(true,true,false,0));
    CHECK(!SurfaceEffect::pass(true,true,true,GpuFrame::kMost-1));
    CHECK(SurfaceEffect::pass(true,true,true,GpuFrame::kMost-2));
}

TEST(gpu_scenes_distortion_reuses_stored_depth_for_uber_bloom) {
    for (unsigned flags = 0; flags < 128; ++flags) {
        const bool scaled = flags & 1, uber = flags & 2, bloom = flags & 4;
        const bool keep = flags & 8, light = flags & 16, lens = flags & 32, death = flags & 64;
        const bool before = keep || light || lens || death;
        const auto ordinary = WorldDepth::choose(scaled, uber, bloom, before, false);
        CHECK(ordinary.store == before);
        CHECK(ordinary.sky_mask == (scaled && uber && bloom && !before));
        if (scaled) {
            const auto glass = WorldDepth::choose(scaled, uber, bloom, before, true);
            CHECK(glass.store && !glass.sky_mask);
        }
    }
}

TEST(gpu_scenes_mirror_and_distortion_fit_with_uber_or_separate_light) {
    // All four optional scenes, the longest hit sequence and the actual light passes.
    for (int flags = 0; flags < 32; ++flags) {
        const bool small = flags & 1, mirror = flags & 2, smoke = flags & 4, empty = flags & 8, uber = flags & 16;
        const int budget = GpuFrame::world_budget(small, mirror, smoke, empty, uber);
        const bool bend = SurfaceEffect::pass(true, true, true, budget);
        GpuFrame f{};
        const auto draw = [&](GpuScene::Id id) {
            CHECK(!f.full());
            f.add(id, f.scenes + 1, id == GpuScene::Last);
        };
        if (small) draw(GpuScene::Small);
        if (mirror) draw(GpuScene::Mirror);
        if (smoke) draw(GpuScene::Smoke);
        if (bend) { draw(GpuScene::Opaque); draw(GpuScene::Distortion); }
        draw(GpuScene::World);
        if (empty) draw(GpuScene::Empty);
        if (!uber) draw(GpuScene::CheapHaze);
        draw(GpuScene::CheapGlow);
        draw(GpuScene::CheapBlur);
        if (uber) draw(GpuScene::LightUber240);
        else { draw(GpuScene::CheapJoin); draw(GpuScene::Fog); draw(GpuScene::Flash); }
        draw(GpuScene::CheapLens);
        draw(GpuScene::CheapLensBlur);
        draw(GpuScene::CheapLensJoin);
        draw(GpuScene::TaserField);
        draw(GpuScene::Last);
        CHECK_EQ(int(f.scenes), budget + (bend ? 2 : 0));
        CHECK(bend == (uber || int(small) + int(mirror) + int(smoke) + int(empty) <= 2));
        if (flags == 31) CHECK_EQ(int(f.scenes), 15);
    }
}
