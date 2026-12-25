#include <cstdio>
#include <fstream>
#include <iterator>

#include "temp_dir.h"
#include "test.h"
#include "vita/gpu_scenes.h"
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
    CHECK(std::string(GpuScene::name(GpuScene::LightUber240)) == "light_uber_240" && GpuScene::LightUber240 + 1 == GpuScene::Count);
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
