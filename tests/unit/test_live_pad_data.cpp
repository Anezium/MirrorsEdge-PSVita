// Real cooked camera + raw physical pad proof. Forked to isolate the engine's
// process-lifetime subsystem registries, like the existing replay fixture.
#include "core/scenario.h"
#include "core/game.h"
#include "core/player.h"
#include "core/world.h"
#include "core/package.h"
#include "core/animtree.h"
#include "core/props.h"
#include "core/movement.h"
#include "test.h"
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
using namespace amr;
namespace {
class PadHost : public ScenarioHost {
public:
    double now_ms() override { return 0; }
    bool file_exists(const std::string& p) override {
        FILE* f = std::fopen(p.c_str(), "rb"); if (!f) return false; std::fclose(f); return true;
    }
    std::unique_ptr<Package> load_package(const std::string& p, bool, std::string* e) override {
        return Package::load_file(p, e);
    }
    void log(const std::string&) override {}
    void error(const std::string& text) override { std::printf("    %s\n", text.c_str()); }
};
int live_proof() {
    PadHost host;
    ScenarioOptions opt;
    const char* data = std::getenv("AMR_PACKAGE_DIR");
    opt.package_dir = data ? data : "../amr-data/packages";
    opt.live_pad = true;
    opt.ticks = 240;
    CHECK(host.file_exists(opt.package_dir + "/AliceGame.upk"));
    if (!host.file_exists(opt.package_dir + "/AliceGame.upk")) return 1;
    Vec3 start{}, previous{};
    float raw_max = 0.f, raw_previous = 0.f, root_reset = 0.f, min_boom = 1e9f;
    float check_floor_max = 200.f, check_floor_reset = 100.f;
    int moving = 0, root_frames = 0, camera_hidden = 0;
    opt.frames.begin = [&](const ScenarioFrame& f, float* dt) {
        if (f.frame == 0) start = previous = f.world->get_vec(f.game->pawn, "Location");
        const float sequence[] = {.02f, .04f, .025f, .035f};
        *dt = sequence[f.frame % 4];
        PadSample pad; pad.dt = *dt;
        pad.ly = f.frame >= 30 && f.frame < 170 ? 0 : 128;
        f.player->apply_pad(pad);
        return true;
    };
    opt.frames.end = [&](const ScenarioFrame& f, double) {
        auto& w = *f.world;
        auto* pawn = f.game->pawn;
        Vec3 pos = w.get_vec(pawn, "Location");
        CHECK(pos.x <= previous.x + .01f); // west-facing corridor: never roll back
        const float dx = pos.x - previous.x, dy = pos.y - previous.y;
        CHECK(std::sqrt(dx*dx + dy*dy) <= 585.f * .04f + .1f);
        if (dx < -.1f) ++moving;
        previous = pos;
        PlayerCameraPOV pov;
        CHECK(f.player->camera_pov(&pov));
        CHECK(pov.fov >= 60.f && pov.fov <= 120.f);
        // Script GetCameraViewPoint and rendering share these exact cache bits.
        int viewpoint_fields = 0;
        w.event_parms(f.player->player_camera(), "GetCameraViewPoint", {},
            [&](Function* fn, const uint8_t* p) {
                for (auto* field : fn->own_props) {
                    if (names().str(field->name) == "OutCamLoc") {
                        ++viewpoint_fields; CHECK(!std::memcmp(&pov.location, p + field->offset, sizeof(Vec3))); }
                    if (names().str(field->name) == "OutCamRot") {
                        ++viewpoint_fields; CHECK(!std::memcmp(&pov.rotation, p + field->offset, sizeof(Rot3))); }
                }
            });
        CHECK_EQ(viewpoint_fields, 2);
        float ex = pov.location.x-pos.x, ey=pov.location.y-pos.y;
        const float boom = std::sqrt(ex*ex+ey*ey);
        min_boom = std::min(boom, min_boom);
        bool hidden = w.get_bool(f.player->player_camera(), "bAliceHidden");
        camera_hidden += hidden;
        if (!hidden) CHECK(boom > 34.f); // camera outside Alice's collision cylinder
        Object* mesh = nullptr;
        auto* mp = w.prop_of(pawn, "Mesh");
        if (mp) std::memcpy(&mesh, pawn->props + mp->offset, sizeof mesh);
        auto* tree = animtree_runtime(w, mesh);
        CHECK(tree && tree->valid());
        if (tree && tree->valid()) {
            const bool london = tree->mesh()->name.find("AliceL") != std::string::npos;
            std::vector<BoneXform> raw, locked;
            CHECK(tree->render_bones(&raw)); CHECK(tree->render_bones(&locked, true));
            for (size_t i = 0; i < tree->mesh()->bones.size(); ++i) {
                const auto& bone = tree->mesh()->bones[i];
                if (bone.name != "Bip01") continue;
                CHECK_NEAR(locked[i].pos.y, bone.ref.pos.y, 1e-5);
                // In-place drops forward (Y) travel and keeps the cooked lateral
                // sway. The London clip's sway is small but not bit-zero, so the
                // X/Z equality is measured against that tolerance.
                CHECK_NEAR(raw[i].pos.x, locked[i].pos.x, 1e-3f);
                CHECK_NEAR(raw[i].pos.z, locked[i].pos.z, 1e-3f);
                raw_max = std::max(raw_max, std::fabs(raw[i].pos.y-bone.ref.pos.y));
                if (f.frame > 45 && f.frame < 90) root_reset = std::max(root_reset, raw_previous-raw[i].pos.y);
                raw_previous = raw[i].pos.y;
                ++root_frames;
            }
            if (f.frame == 0) {
                std::printf("    live pad tree %s\n", tree->mesh()->name.c_str());
                // The London AliceL_Run clip's root travel is smaller than the
                // wonderland AliceW_Run clip; both must still prove real travel.
                if (london) { check_floor_max = 150.f; check_floor_reset = 40.f; }
            }
        }
        return true;
    };
    ScenarioStats stats;
    CHECK_EQ(run_scenario(host, opt, &stats), 0);
    CHECK_EQ(stats.script_error_groups, size_t(0));
    CHECK_EQ(stats.ticks_done, opt.ticks);
    CHECK(start.x - previous.x > 1000.f);
    CHECK(moving > 60); CHECK_EQ(root_frames, opt.ticks);
    CHECK(raw_max > check_floor_max); CHECK(root_reset > check_floor_reset);
    std::printf("    live pad: %d frames, west %.2f uu, moving %d, root drift %.2f reset %.2f locked Y; min camera XY %.2f, hidden %d, script errors %zu\n",
        stats.ticks_done,start.x-previous.x,moving,raw_max,root_reset,min_boom,camera_hidden,stats.script_error_groups);
    return amrtest::g_failures ? 1 : 0;
}
int jamb_slide_proof() {
    // The attended pad's first door-corner stop: the box stands in the doorway
    // with its -x face exactly on BlockingVolume_11's jamb edge (tri863 at
    // y 2352.749, x <= 34845.336) and the stick asks for the shouted diagonal,
    // south through the opening with a west component. The recorded pose and
    // controller yaw are the host replay's at frame 23506.
    PadHost host;
    ScenarioOptions opt;
    const char* data = std::getenv("AMR_PACKAGE_DIR");
    opt.package_dir = data ? data : "../amr-data/packages";
    opt.live_pad = true;
    opt.ticks = 120;
    const Vec3 jamb{34869.94f, 2348.09f, 116782.99f};
    Vec3 last{};
    int at = 0;
    opt.frames.begin = [&](const ScenarioFrame& f, float* dt) {
        *dt = .027f;
        if (f.frame == 20) {
            f.world->set_vec(f.game->pawn, "Location", jamb);
            f.world->set_rot(f.game->pawn, "Rotation", Rot3{0,-18744,0});
            f.world->set_rot(f.game->player_controller, "Rotation", Rot3{0,-18744,0});
            last = jamb;
            at = 20;
        }
        PadSample pad; pad.dt = *dt;
        pad.ly = 0;  // full forward, in the controller's south-south-west facing
        f.player->apply_pad(pad);
        return true;
    };
    opt.frames.end = [&](const ScenarioFrame& f, double) {
        if (f.frame > at) last = f.world->get_vec(f.game->pawn, "Location");
        return true;
    };
    ScenarioStats stats;
    CHECK_EQ(run_scenario(host, opt, &stats), 0);
    CHECK_EQ(stats.script_error_groups, size_t(0));
    const float dy = jamb.y - last.y;  // south through the doorway
    std::printf("    jamb slide: south %.2f uu in %d frames, end (%.2f %.2f)\n", dy,
                opt.ticks - at, last.x, last.y);
    // The slide stops on StaticMeshActor_210_SMC's convex hull behind the
    // doorway (tri113912, normal +Y) with the jamb still on the west, so the
    // pawn ends in a real corner; before CO it never left the jamb (0.00 uu).
    CHECK(dy > 10.f);
    return amrtest::g_failures ? 1 : 0;
}

int wall_turn_proof() {
    PadHost host;
    ScenarioOptions opt;
    const char* data = std::getenv("AMR_PACKAGE_DIR");
    opt.package_dir = data ? data : "../amr-data/packages";
    opt.live_pad = true;
    opt.ticks = 380;
    const Vec3 stuck{34869.38f, 2355.25f, 116782.99f};
    Vec3 last{};
    opt.frames.begin = [&](const ScenarioFrame& f, float* dt) {
        *dt = .02f;
        if (f.frame == 200) {
            f.world->set_vec(f.game->pawn, "Location", stuck);
            f.world->set_rot(f.game->pawn, "Rotation", Rot3{0,-21579,0});
            f.world->set_rot(f.game->player_controller, "Rotation", Rot3{0,0,0});
            for (const Vec3 delta : {Vec3{-10,0,0}, Vec3{0,-10,0}, Vec3{10,0,0}}) {
                SweepHit hit;
                const bool blocked = movement_collision()->sweep_cylinder(stuck,
                    Vec3{stuck.x+delta.x,stuck.y+delta.y,stuck.z},34,78,&hit);
                std::printf("    stuck probe delta %.0f %.0f hit %d source %s tri %d actor %s comp %s t %.6f normal %.3f %.3f %.3f\n",
                    delta.x,delta.y,int(blocked),collision_source_name(hit.source),hit.triangle,
                    hit.actor ? hit.actor->path().c_str() : "None",
                    hit.component ? hit.component->path().c_str() : "None",
                    hit.time,hit.normal.x,hit.normal.y,hit.normal.z);
                // The box stands with its -x face on the jamb's vertical edge
                // (BlockingVolume_11 tri865's corner at x 34845.336): west runs
                // into the volume, while east and south run along the edge and
                // only touch it. A t=0 contact that the move does not enter is
                // a graze, not a block (CO: the door corner must not pin the
                // pawn). Before that rule south falsely blocked.
                if (delta.x < 0) CHECK(blocked);
                else CHECK(!blocked);
            }
        }
        PadSample pad; pad.dt = *dt;
        pad.ly = f.frame >= 200 && f.frame < 300 ? 0 : 128; // camera faces east; turn out of the recorded corner
        f.player->apply_pad(pad);
        return true;
    };
    opt.frames.end = [&](const ScenarioFrame& f, double) {
        last = f.world->get_vec(f.game->pawn, "Location");
        return true;
    };
    ScenarioStats stats;
    CHECK_EQ(run_scenario(host, opt, &stats), 0);
    CHECK_EQ(stats.script_error_groups, size_t(0));
    const float dx=last.x-stuck.x,dy=last.y-stuck.y;
    std::printf("    stopped east escape: %.2f uu (%.2f %.2f)\n", std::sqrt(dx*dx+dy*dy),dx,dy);
    CHECK(std::sqrt(dx*dx+dy*dy) > 50.f);
    return amrtest::g_failures ? 1 : 0;
}

int instant_turn_proof(int lx, int ly, int yaw) {
    PadHost host; ScenarioOptions opt;
    const char* data = std::getenv("AMR_PACKAGE_DIR");
    opt.package_dir = data ? data : "../amr-data/packages";
    opt.live_pad = true; opt.ticks = 64;
    Vec3 start{};
    opt.frames.begin = [&](const ScenarioFrame& f, float* dt) {
        *dt = 1.f / 30.f;
        if (f.frame == 60) start = f.world->get_vec(f.game->pawn, "Location");
        PadSample p; p.dt = *dt;
        if (f.frame >= 60) { p.lx = lx; p.ly = ly; }
        f.player->apply_pad(p); return true;
    };
    opt.frames.end = [&](const ScenarioFrame& f, double) {
        if (f.frame == 1) {
            CHECK_NEAR(f.world->get_float(f.game->pawn, "MaxRunningSpeed"), 400.f, 1e-5f);
            CHECK_NEAR(f.world->get_float(f.game->pawn, "MaxWalkingSpeed"), 150.f, 1e-5f);
            CHECK_EQ(f.world->get_byte(f.game->pawn, "CamBehaviorStyle"),1);
            CHECK_NEAR(f.world->get_float(f.game->pawn, "AliceCameraFOV"),70.f,1e-5f);
        }
        if (f.frame < 60) return true;
        const int actual = f.world->get_rot(f.game->pawn, "Rotation").yaw;
        int delta = (actual - yaw) & 65535; if (delta > 32767) delta -= 65536;
        if (f.frame == 60) CHECK(std::abs(delta) <= 2); // original: full requested yaw in one update
        PlayerCameraPOV pov; CHECK(f.player->camera_pov(&pov));
        CHECK_EQ(pov.rotation.yaw, -32768); // stationary turn keeps input/view basis
        Vec3 pos = f.world->get_vec(f.game->pawn, "Location");
        const float distance = std::hypot(pos.x-start.x, pos.y-start.y);
        if (f.frame == 60) CHECK_NEAR(distance, 0.f, 1e-5f);
        if (f.frame == 62) CHECK(distance > .1f); // cooked gate releases next update
        return true;
    };
    ScenarioStats stats; CHECK_EQ(run_scenario(host,opt,&stats),0);
    CHECK_EQ(stats.script_error_groups,size_t(0));
    return amrtest::g_failures ? 1 : 0;
}

int walk_cadence_proof() {
    PadHost host; ScenarioOptions opt;
    const char* data=std::getenv("AMR_PACKAGE_DIR");
    opt.package_dir=data?data:"../amr-data/packages";opt.live_pad=true;opt.ticks=150;
    int walks=0;
    animtree_set_trace_options(false,1);
    animtree_set_frame_observer([&](const AnimFrameTrace& trace) {
        for (const auto& leaf:trace.leaves) if (leaf.weight>.9f && leaf.sequence=="AliceL_Walk") {
            CHECK_NEAR(leaf.rate,1.2f,1e-5f);++walks;
        }
    });
    opt.frames.begin=[&](const ScenarioFrame& frame,float* dt) {
        *dt=1.f/30.f;PadSample pad;pad.dt=*dt;pad.ly=frame.frame>=30?71:128;
        frame.player->apply_pad(pad);return true;
    };
    ScenarioStats stats;CHECK_EQ(run_scenario(host,opt,&stats),0);
    CHECK_EQ(stats.script_error_groups,size_t(0));CHECK(walks>20);
    animtree_set_frame_observer({});return amrtest::g_failures?1:0;
}

}
TEST(live_pad_cooked_camera_and_in_place_locomotion_required_data) {
    std::fflush(stdout);
    pid_t child = fork(); CHECK(child >= 0); if (child < 0) return;
    if (!child) { int rc = live_proof(); std::fflush(stdout); _exit(rc); }
    int result = 0;
    CHECK_EQ(waitpid(child, &result, 0), child); CHECK(WIFEXITED(result));
    if (WIFEXITED(result)) CHECK_EQ(WEXITSTATUS(result), 0);
}

TEST(live_pad_slides_along_the_recorded_door_jamb_required_data) {
    std::fflush(stdout);
    pid_t child = fork(); CHECK(child >= 0); if (child < 0) return;
    if (!child) { int rc = jamb_slide_proof(); std::fflush(stdout); _exit(rc); }
    int result = 0;
    CHECK_EQ(waitpid(child, &result, 0), child); CHECK(WIFEXITED(result));
    if (WIFEXITED(result)) CHECK_EQ(WEXITSTATUS(result), 0);
}

TEST(live_pad_stationary_fast_turn_escapes_recorded_corner_required_data) {
    std::fflush(stdout);
    pid_t child = fork(); CHECK(child >= 0); if (child < 0) return;
    if (!child) { int rc = wall_turn_proof(); std::fflush(stdout); _exit(rc); }
    int result = 0;
    CHECK_EQ(waitpid(child, &result, 0), child); CHECK(WIFEXITED(result));
    if (WIFEXITED(result)) CHECK_EQ(WEXITSTATUS(result), 0);
}

TEST(live_pad_original_instant_turn_90_135_180_required_data) {
    const int cases[][3] = {{255,128,-16384},{255,255,-8192},{128,255,0}};
    for (const auto& c : cases) {
        std::fflush(stdout); pid_t child = fork(); CHECK(child >= 0);
        if (child < 0) return;
        if (!child) { int rc = instant_turn_proof(c[0],c[1],c[2]); std::fflush(stdout); _exit(rc); }
        int result = 0; CHECK_EQ(waitpid(child,&result,0),child); CHECK(WIFEXITED(result));
        if (WIFEXITED(result)) CHECK_EQ(WEXITSTATUS(result),0);
    }
}

TEST(live_pad_original_walk_clip_and_cadence_required_data) {
    std::fflush(stdout);pid_t child=fork();CHECK(child>=0);if(child<0)return;
    if(!child){int rc=walk_cadence_proof();std::fflush(stdout);_exit(rc);}
    int result=0;CHECK_EQ(waitpid(child,&result,0),child);CHECK(WIFEXITED(result));
    if(WIFEXITED(result))CHECK_EQ(WEXITSTATUS(result),0);
}
