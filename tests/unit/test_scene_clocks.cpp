// The clocks that a scene asks of the console (src/vita/scene_clocks.h), on a false power interface.
#include "test.h"
#include "vita/scene_clocks.h"
#include <string>

using namespace amr::vita;

namespace {

// What the console showed on 31 December 2026: a program that finds 222 MHz left by another title reads 222,
// but the GPU runs slower until the clock really changes. `real` is what the hardware does.
struct Domain {
    int reads = 0;
    bool real = true;
    int refuse = 0;  // this value is refused, as the console refuses 222 for the crossbar
    int calls = 0;
};
Domain arm, bus, gpu, xbar;

template<Domain& d> int get() { return d.reads; }
template<Domain& d> int set(int mhz) {
    ++d.calls;
    if (mhz == d.refuse) return -2144665600;
    if (mhz != d.reads) d.real = true;
    d.reads = mhz;
    return 0;
}
const ClockPorts ports{{get<arm>, set<arm>}, {get<bus>, set<bus>}, {get<gpu>, set<gpu>}, {get<xbar>, set<xbar>}};

// The values of a normal start in the console's logs. A clock at its highest step was left there.
void start(int arm_mhz = 333, int gpu_mhz = 111, int xbar_mhz = 111) {
    arm = {arm_mhz, arm_mhz != 444};
    bus = {222};  // so on every start in the logs
    gpu = {gpu_mhz, gpu_mhz != 222};
    xbar = {xbar_mhz, xbar_mhz != 166};
}
bool all_real() { return arm.real && bus.real && gpu.real && xbar.real; }
bool reads(int a, int b, int g, int x) { return arm.reads == a && bus.reads == b && gpu.reads == g && xbar.reads == x; }

struct Log {
    std::FILE* file = std::tmpfile();
    ~Log() { std::fclose(file); }
    std::string text() {
        std::string out;
        std::rewind(file);
        for (int c; (c = std::fgetc(file)) != EOF;) out += char(c);
        std::fseek(file, 0, SEEK_END);
        return out;
    }
    bool has(const char* line) { return text().find(line) != std::string::npos; }
};

}  // namespace

TEST(scene_clocks_a_normal_start_is_raised_and_put_back) {
    start();
    Log log;
    {
        SceneClocks clocks(log.file, ports, false);
        CHECK(reads(444, 222, 222, 166));
        CHECK(all_real());
        CHECK(log.has("clock gpu before 111 target 222 rc 0 actual 222 MHz\n"));
    }
    CHECK(reads(333, 222, 111, 111));
    CHECK(!log.has("ERROR"));
}

TEST(scene_clocks_a_raised_clock_left_by_another_title_is_really_set) {
    start(444, 222, 166);
    bus.real = false;
    Log log;
    {
        SceneClocks clocks(log.file, ports, false);
        CHECK(reads(444, 222, 222, 166));
        CHECK(arm.calls && bus.calls && gpu.calls && xbar.calls);
        CHECK(all_real());
        CHECK(log.has("clock gpu before 222 target 222 rc 0 actual 222 MHz\n"));
    }
    // The next title must not find what this one found.
    CHECK(reads(333, 222, 111, 111));
}

TEST(scene_clocks_a_clock_between_the_two_comes_back) {
    start(222, 166, 83);
    Log log;
    {
        SceneClocks clocks(log.file, ports, false);
        CHECK(reads(444, 222, 222, 166));
        CHECK(all_real());
    }
    CHECK(reads(222, 222, 166, 83));
}

TEST(scene_clocks_a_refused_clock_is_an_error_line) {
    start();
    gpu.refuse = 222;
    Log log;
    {
        SceneClocks clocks(log.file, ports, false);
        CHECK(log.has("ERROR clock gpu: 222 MHz refused, rc -2144665600"));
        CHECK(!log.has("ERROR clock arm"));
        CHECK(reads(444, 222, gpu.reads, 166));
        CHECK(gpu.reads != 222 && gpu.reads >= 111);  // the step below stays, never less than before
    }
    CHECK(reads(333, 222, 111, 111));
}

TEST(scene_clocks_the_333_experiment_lowers_and_raises_the_processor) {
    for (const int before : {222, 333, 444}) {
        start(before);
        Log log;
        {
            SceneClocks clocks(log.file, ports, true);
            CHECK(reads(333, 222, 222, 166));
            CHECK(arm.calls > 0);
            CHECK(all_real());
        }
        CHECK(reads(before == 222 ? 222 : 333, 222, 111, 111));
        CHECK(!log.has("ERROR"));
    }
}

TEST(scene_clocks_two_scenes_of_one_program) {
    start(333, 222, 111);
    Log log;
    for (int scene = 0; scene < 2; ++scene) {
        SceneClocks clocks(log.file, ports, false);
        CHECK(reads(444, 222, 222, 166));
        CHECK(all_real());
    }
    CHECK(reads(333, 222, 111, 111));
}
