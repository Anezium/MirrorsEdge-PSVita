// Host probe for the engine world. It parses the command line, prints through
// stdout and gives the shared scenario (src/core/scenario.h) the host's file
// and clock services: the load, link, instantiate, config, level, game-startup
// and tick sequence itself lives in Scenario and is the same code the Vita app
// runs.
//
//   amr_world <dir> [--ticks N] [--dt S] [--level Pkg]... [--errors N]
//             [--input "axis:first-last[:value],..."] [--every N]
//             [--coalesced FILE] [--kismet-trace] [--release-packages]
//
// The local player is created between Login and PostLogin (player.h); every
// frame the raw input axes are written on its PlayerInput, the world's actor
// ticks run, then PlayerTick. --input drives the raw axes ("forward" is
// aBaseY, "turn" aTurn, ...) over inclusive frame ranges; --every prints the
// pawn pose every N frames.
//
// Default levels: Chapter1_L1_P (persistent, holds WorldInfo) and
// Chapter1_L1_Doctor_Ins (the orphanage hallway). Without --coalesced the tool
// looks for Coalesced_INT.bin in the packages directory and its parent.
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <memory>
#include <string>
#include <vector>

#include "core/package.h"
#include "core/scenario.h"

using namespace amr;

namespace {

class HostPlatform : public ScenarioHost {
public:
    double now_ms() override {
        using clock = std::chrono::steady_clock;
        static const clock::time_point origin = clock::now();
        return std::chrono::duration<double, std::milli>(clock::now() - origin).count();
    }

    std::unique_ptr<Package> load_package(const std::string& path, bool stream,
                                          std::string* error) override {
        return stream ? Package::load_file(path, Package::Mode::kStream, error)
                      : Package::load_file(path, error);
    }

    bool file_exists(const std::string& path) override {
        if (std::FILE* f = std::fopen(path.c_str(), "rb")) {
            std::fclose(f);
            return true;
        }
        return false;
    }

    void log(const std::string& line) override {
        std::fwrite(line.data(), 1, line.size(), stdout);
        std::fputc('\n', stdout);
    }

    void error(const std::string& text) override {
        std::fprintf(stderr, "%s\n", text.c_str());
    }
};

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr,
                     "usage: %s <dir> [--ticks N] [--dt S] [--level Pkg]... [--errors N] "
                     "[--input A:F-L[:V],...] [--every N] [--coalesced FILE]\n",
                     argv[0]);
        return 2;
    }
    ScenarioOptions opt;
    opt.package_dir = argv[1];
    opt.ticks = 90;
    opt.dt = 1.f / 30.f;
    opt.max_errors = 40;
    int every = 0;
    bool kismet_trace = false;
    std::string input_text;
    for (int i = 2; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--ticks") && i + 1 < argc) opt.ticks = std::atoi(argv[++i]);
        else if (!std::strcmp(argv[i], "--dt") && i + 1 < argc) opt.dt = float(std::atof(argv[++i]));
        else if (!std::strcmp(argv[i], "--level") && i + 1 < argc) opt.levels.push_back(argv[++i]);
        else if (!std::strcmp(argv[i], "--errors") && i + 1 < argc) opt.max_errors = std::stoul(argv[++i]);
        else if (!std::strcmp(argv[i], "--every") && i + 1 < argc) every = std::atoi(argv[++i]);
        else if (!std::strcmp(argv[i], "--input") && i + 1 < argc) input_text = argv[++i];
        else if (!std::strcmp(argv[i], "--coalesced") && i + 1 < argc) opt.coalesced = argv[++i];
        else if (!std::strcmp(argv[i], "--kismet-trace")) kismet_trace = true;
        else if (!std::strcmp(argv[i], "--release-packages")) opt.release_packages = true;
    }
    opt.every = every;
    opt.kismet_trace = kismet_trace;
    if (!input_text.empty()) {
        std::string why;
        bool ok = false;
        try {
            ok = parse_input_schedule(input_text, &opt.inputs, &why);
        } catch (const std::exception& e) {
            why = e.what();
        }
        if (!ok) {
            std::fprintf(stderr, "--input: %s\n", why.c_str());
            return 2;
        }
    }

    HostPlatform platform;
    ScenarioStats stats;
    int rc = run_scenario(platform, opt, &stats);
    return rc == 2 ? 2 : (rc == 0 ? 0 : 1);
}
