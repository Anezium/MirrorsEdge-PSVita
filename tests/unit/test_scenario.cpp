// Tests for the shared scenario's front-end parsing and its failure paths.
// The full run needs the game's packages; the host amr_world and the Vita3K run
// exercise it (REPORT-M).
#include <string>
#include <vector>

#include "core/package.h"
#include "core/scenario.h"
#include "test.h"

using namespace amr;
using namespace amrtest;

namespace {

class FakeHost : public ScenarioHost {
public:
    double now_ms() override { return 1.0; }
    std::unique_ptr<Package> load_package(const std::string& path, bool stream,
                                          std::string* error) override {
        (void)stream;
        (void)error;
        ++loads;
        last_path = path;
        return nullptr;
    }
    bool file_exists(const std::string&) override { return false; }
    void log(const std::string& line) override { lines.push_back(line); }
    void error(const std::string& text) override { errors.push_back(text); }

    int loads = 0;
    std::string last_path;
    std::vector<std::string> lines;
    std::vector<std::string> errors;
};

}  // namespace

TEST(scenario_parses_the_input_schedule) {
    std::vector<InputRange> ranges;
    std::string why;
    CHECK(parse_input_schedule("forward:30-150", &ranges, &why));
    CHECK_EQ(ranges.size(), size_t(1));
    if (ranges.size() == 1) {
        CHECK(ranges[0].axis == "aBaseY");
        CHECK_EQ(ranges[0].first, 30);
        CHECK_EQ(ranges[0].last, 150);
        CHECK_NEAR(ranges[0].value, 1.0, 1e-6);
    }

    ranges.clear();
    CHECK(parse_input_schedule("back:1-2:0.5,turnkey:3-4", &ranges, &why));
    CHECK_EQ(ranges.size(), size_t(2));
    if (ranges.size() == 2) {
        CHECK(ranges[0].axis == "aBaseY");
        CHECK_NEAR(ranges[0].value, -0.5, 1e-6);
        CHECK(ranges[1].axis == "aBaseX");
        CHECK_EQ(ranges[1].value, 1.f);
    }

    ranges.clear();
    CHECK(!parse_input_schedule("sideways:1-2", &ranges, &why));
    CHECK(why.find("unknown input axis") != std::string::npos);
    CHECK(!parse_input_schedule("forward", &ranges, &why));
    CHECK(why.find("no frame range") != std::string::npos);
}

TEST(scenario_parses_the_vita_run_config) {
    RunConfig cfg;
    std::string why;
    CHECK(parse_run_config("# a comment\n\n ticks 300\ninput forward:30-150,turn:60-90\n"
                           "every 30\ndt 0.02\n",
                           &cfg, &why));
    CHECK_EQ(cfg.ticks, 300);
    CHECK_EQ(cfg.every, 30);
    CHECK_NEAR(cfg.dt, 0.02, 1e-6);
    CHECK(cfg.input == "forward:30-150,turn:60-90");

    RunConfig defaults;
    CHECK(parse_run_config("", &defaults, &why));
    CHECK_EQ(defaults.ticks, 900);
    CHECK_EQ(defaults.every, 0);
    CHECK_NEAR(defaults.dt, 1.0 / 30.0, 1e-6);
    CHECK(defaults.input == "forward:30-150");

    CHECK(!parse_run_config("tick 900\n", &cfg, &why));
    CHECK(why.find("unknown key") != std::string::npos);
    CHECK(!parse_run_config("ticks many\n", &cfg, &why));
    CHECK(why.find("bad value") != std::string::npos);
}

TEST(scenario_stops_at_the_first_package_failure) {
    FakeHost host;
    ScenarioOptions opt;
    opt.package_dir = "missing";
    ScenarioStats st;
    const int rc = run_scenario(host, opt, &st);
    CHECK_EQ(rc, 1);
    CHECK_EQ(st.exit_code, 1);
    CHECK_EQ(st.packages_loaded, 0);
    CHECK_EQ(st.packages_failed, 1);
    CHECK_EQ(host.loads, 1);
    CHECK(host.last_path == "missing/Core.upk");
    CHECK_EQ(host.errors.size(), size_t(1));
    CHECK(host.errors[0].find("Core:") == 0);
    CHECK(host.lines.empty());  // nothing is printed before the load completes
}

TEST(scenario_reports_every_failed_package) {
    FakeHost host;
    ScenarioOptions opt;
    opt.package_dir = "missing";
    opt.continue_on_package_error = true;
    ScenarioStats st;
    const int rc = run_scenario(host, opt, &st);
    CHECK_EQ(rc, 1);
    CHECK_EQ(st.packages_failed, 9);  // seven script packages + the two levels
    CHECK_EQ(host.loads, 9);
    CHECK_EQ(host.errors.size(), size_t(10));  // nine package lines, then "no package loaded"
    if (!host.errors.empty())
        CHECK(host.errors.back() == "no package loaded");
}

TEST(run_config_collision_verify_is_explicit_and_off_by_default) {
    RunConfig cfg;std::string why;
    CHECK(parse_run_config("",&cfg,&why));CHECK(!cfg.collision_verify);
    CHECK(parse_run_config("collision_verify 1\n",&cfg,&why));CHECK(cfg.collision_verify);
    CHECK(parse_run_config("collision_verify 0\n",&cfg,&why));CHECK(!cfg.collision_verify);
    CHECK(!parse_run_config("collision_verify 2\n",&cfg,&why));
}

TEST(scenario_headless_startup_set_and_profile_config) {
    RunConfig cfg; std::string why;
    CHECK(parse_run_config("level Chapter1_W1_P\nlevel Chapter1_W1_VoT_06_NPC\nmemory 1\nexclusive_profile 1\n", &cfg, &why));
    CHECK_EQ(cfg.levels.size(), size_t(2)); CHECK(cfg.memory_report); CHECK(cfg.exclusive_profile);
    CHECK(!parse_run_config("level ../escape\n", &cfg, &why));
    CHECK(!parse_run_config("exclusive_profile yes\n", &cfg, &why));
    CHECK(parse_run_config("ticks 120\n", &cfg, &why));
    CHECK(cfg.levels.empty()); CHECK(!cfg.memory_report); CHECK(!cfg.exclusive_profile);
}

TEST(perf_exclusive_children_are_not_double_counted) {
    perf::reset_exclusive(); perf::exclusive_on = true;
    const auto before = perf::exclusive_now();
    {
        perf::ExclusiveZone outer(perf::kTick);
        { perf::ExclusiveZone child(perf::kVmDispatch); }
        { perf::ExclusiveZone child(perf::kVmDispatch); }
        CHECK(perf::exclusive_top == &outer);
    }
    const auto after = perf::exclusive_now();
    perf::exclusive_on = false;
    CHECK(perf::exclusive_top == nullptr);
    CHECK_EQ(perf::exclusive_rows[perf::kTick].calls, uint64_t(1));
    CHECK_EQ(perf::exclusive_rows[perf::kVmDispatch].calls, uint64_t(2));
    CHECK(perf::exclusive_rows[perf::kTick].ns + perf::exclusive_rows[perf::kVmDispatch].ns <= after - before);
    perf::reset_exclusive();
}

TEST(scenario_parses_begin_route_and_rejects_unknown_policy) {
    RunConfig cfg; std::string why;
    CHECK(cfg.begin_route == "original");
    CHECK(ScenarioOptions{}.begin_route == "original");
    CHECK(parse_run_config("begin_route original", &cfg, &why)); CHECK(cfg.begin_route == "original");
    CHECK(parse_run_config("begin_route legacy", &cfg, &why)); CHECK(cfg.begin_route == "legacy");
    CHECK(!parse_run_config("begin_route mixed", &cfg, &why));
}

TEST(scenario_collision_source_is_explicit_and_legacy_by_default) {
    RunConfig cfg; std::string why;
    CHECK(parse_run_config("", &cfg, &why)); CHECK(!cfg.collision_cooked_flags);
    CHECK(parse_run_config("collision_source cooked_flags", &cfg, &why)); CHECK(cfg.collision_cooked_flags);
    CHECK(parse_run_config("collision_source legacy", &cfg, &why)); CHECK(!cfg.collision_cooked_flags);
    CHECK(!parse_run_config("collision_source guessed", &cfg, &why));
}
