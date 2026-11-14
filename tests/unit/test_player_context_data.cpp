// Isolated required-data integration executable: run_scenario retains global
// native subsystem owners; do not run it before unrelated fixture worlds.
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include "core/scenario.h"
#include "core/game.h"
#include "core/player.h"
#include "core/props.h"
#include "core/world.h"
#include "core/package.h"
#include "test.h"
using namespace amr;
using namespace amrtest;

namespace {
class PlayerDataHost : public ScenarioHost {
public:
    double now_ms() override { return 0; }
    bool file_exists(const std::string& path) override {
        FILE* f = std::fopen(path.c_str(), "rb");
        if (!f) return false;
        std::fclose(f); return true;
    }
    std::unique_ptr<Package> load_package(const std::string& path, bool, std::string* err) override {
        return Package::load_file(path, err);
    }
    bool pressed = false;
    std::string action_log;
    void log(const std::string& line) override {
        if (line.find(": context press accepted") != std::string::npos) {
            pressed = true;
            action_log = line;
        }
    }
    void error(const std::string& s) override { std::printf("    %s\n", s.c_str()); }
};
}

// Required-data test: missing private assets fail explicitly, never count an
// early return as executed evidence. Run in its own executable.
TEST(player_context_real_route_required_data) {
    PlayerDataHost host;
    ScenarioOptions opt;
    const char* packages = std::getenv("AMR_PACKAGE_DIR");
    opt.package_dir = packages ? packages :
        "/Users/anezium/vita-j0/madness-spike/amr-data/packages";
    CHECK(host.file_exists(opt.package_dir + "/AliceGame.upk"));
    if (!host.file_exists(opt.package_dir + "/AliceGame.upk")) return;
    opt.route = "chapter1_progress";
    opt.ticks = 260;
    int press = 0, release = 0;
    bool observed_actor = false;
    int press_frame = -1;
    opt.frames.begin = [&](const ScenarioFrame& frame, float*) {
        // Route press goes through the same public entry point as a manual
        // sample. A held sample here must not dispatch a second call.
        if (host.pressed && press == 0) {
            press_frame = frame.frame;
            Object* pawn = frame.game->pawn;
            Property* p = pawn->cls->find_prop(names().make("CurrentContextActor"));
            Object* ctx = nullptr;
            if (p) std::memcpy(&ctx, pawn->props + p->offset, sizeof ctx);
            observed_actor = ctx != nullptr;
            auto held = frame.player->set_context_button(true);
            CHECK(held.accepted && !held.changed && !held.dispatched);
            ++press;
        }
        if (press_frame >= 0 && frame.frame == press_frame + 1) {
            auto up = frame.player->set_context_button(false);
            CHECK(up.accepted && !up.changed && !up.dispatched);
            ++release;
        }
        return true;
    };
    ScenarioStats st;
    CHECK_EQ(run_scenario(host, opt, &st), 0);
    CHECK_EQ(st.script_error_groups, size_t(0));
    CHECK(host.action_log.find("accepted 1, dispatched 1, script ok 1") != std::string::npos);
    CHECK(host.action_log.find("diagnostic activation disabled") != std::string::npos);
    CHECK(observed_actor);
    CHECK_EQ(press, 1);
    CHECK_EQ(release, 1);
}
