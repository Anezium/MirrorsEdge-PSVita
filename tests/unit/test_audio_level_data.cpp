// Real cooked cue/range regression. Separate process: native owners persist.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include "core/audio_runtime.h"
#include "core/package.h"
#include "core/scenario.h"
#include "test.h"
using namespace amr;
namespace {
class Host : public ScenarioHost {
public:
    double now_ms() override { return 0; }
    bool file_exists(const std::string& path) override {
        FILE* f = std::fopen(path.c_str(),"rb"); if (!f) return false;
        std::fclose(f); return true;
    }
    std::unique_ptr<Package> load_package(const std::string& path, bool stream, std::string* why) override {
        return Package::load_file(path, stream ? Package::Mode::kStream : Package::default_mode(), why);
    }
    void log(const std::string&) override {}
    void error(const std::string& s) override { std::printf("%s\n",s.c_str()); }
};
double field(const std::string& line, const std::string& key) {
    const auto at = line.find(" " + key + "=");
    CHECK(at != std::string::npos);
    return at == std::string::npos ? 0 : std::stod(line.substr(at + key.size() + 2));
}
}
TEST(audio_route_refreshes_listener_and_respects_cooked_ranges_required_data) {
    Host host;
    ScenarioOptions opt;
    const char* dir = std::getenv("AMR_PACKAGE_DIR");
    opt.package_dir = dir ? dir : "../amr-data/packages";
    CHECK(host.file_exists(opt.package_dir + "/AliceGame.upk"));
    opt.ticks = 900; opt.start = "checkpoint"; opt.route = "chapter1_progress";
    AudioRuntimeOptions audio;
    audio.asset_dir = opt.package_dir + "/../vita-audio";
    audio.trace = audio.level_trace = audio.capture = true;
    audio_set_options(audio);
    ScenarioStats stats;
    CHECK_EQ(run_scenario(host,opt,&stats),0);
    CHECK_EQ(stats.ticks_done,900);
    CHECK_EQ(stats.script_error_groups,size_t(0));
    auto* runtime = audio_instance(); CHECK(runtime);
    if (!runtime) return;
    int violin_ticks = 0, voices = 0;
    double minimum = 1e9, maximum = 0;
    for (const auto& line : runtime->trace_lines()) {
        if (line.rfind("level voice ",0) != 0) continue;
        ++voices;
        CHECK_EQ(field(line,"attenuation"),0.0);
        if (line.find("A2_ViolinSolo_Loop_Mono") == std::string::npos) continue;
        ++violin_ticks;
        minimum = std::min(minimum,field(line,"distance"));
        maximum = std::max(maximum,field(line,"distance"));
        CHECK_NEAR(field(line,"graph"),0.45*0.75,1e-6);
        CHECK_EQ(field(line,"radius_max"),1500.0);
    }
    CHECK(voices > 5000); CHECK_EQ(violin_ticks,855);
    CHECK(minimum > 3000 && minimum < 3300);
    CHECK(maximum > 4000 && maximum < 4100);
}
