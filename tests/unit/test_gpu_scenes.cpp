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
    const auto frame = [&](size_t at) { return int(uint8_t(data[at + 8])); };
    const size_t second = 1280 + 3 * sizeof(GpuFrame);
    CHECK_EQ(frame(640), 1);
    CHECK_EQ(frame(second), 6);  // 4 and 5 were written over
    CHECK_EQ(frame(second + 3 * sizeof(GpuFrame)), 9);
}
