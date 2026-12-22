#include "automation/me_route.h"
#include "me_host_audio.h"
#include "vita/scene_file.h"
#include <fstream>
#include <cstdio>

using namespace amr;
using namespace amr::vita;

int main(int argc, char** argv) try {
    if (argc < 5 || argc > 6) throw std::runtime_error("usage: me_auto_player DATA STAGE ROUTE TABLE [FROM]");
    std::ifstream file(argv[3]);
    auto steps = route::read(file);
    const std::string start = argc == 6 ? argv[5] : steps.front().name;
    route::Player player(steps,30,start);
    std::unique_ptr<FILE,decltype(&std::fclose)> table(std::fopen(argv[4],"w"),std::fclose);
    if (!table) throw std::runtime_error("cannot open table");
    route::Report report(table.get(),30,steps,start);
    me_fall_step = 1.f/60;
    me_edge_push_stops_grab = false;
    Sp01VitaOptions opt;
    opt.chapter = "SP01b";
    opt.root = argv[1];
    opt.stage = argv[2];
    Sp01VitaSession game;
    std::string why;
    if (!game.boot(opt,why) || !game.start(why) ||
        (argc == 6 && !game.resume_checkpoint(start,why))) throw std::runtime_error(why);
    auto& w = game.story().scene.world;
    for (auto& cp : campaign::chapter_for_id(opt.chapter)->checkpoints) {
        auto* obj = sp01::checkpoint(w,cp.name);
        if (!obj) continue;
        const auto p = w.get_vec(obj,"Location");
        std::fprintf(stderr,"spawn %s %.0f %.0f %.0f %d\n",cp.name.c_str(),p.x,p.y,p.z,w.get_rot(obj,"Rotation").yaw);
    }
    int line = -1, move = -1;
    for (int frame = 0; ; ++frame) {
        if (game.pending_zone_swap()) {
            int zone = game.target_zone_index();
            std::vector<SceneBinding> rows;
            if (!load_scene_bindings(game.zone_scene_path(zone),&rows,&why) ||
                !game.commit_zone_swap(zone,SceneBindingPlan(rows),why)) throw std::runtime_error(why);
        }
        auto v = observe(game);
        auto pad = controls(player.tick(v));
        record(report,game,v,player);
        if (frame%15 == 0 || player.line()!=line || move!=v.move || player.done()) {
            line = player.line();
            move = v.move;
            std::fprintf(stderr,"%d E%d %s L%d %.1f %.1f %.1f yaw=%d m=%d dead=%d pad=%d,%d,%d,%u\n",
                frame,game.active_zone_index(),v.checkpoint.c_str(),line,v.x,v.y,v.z,v.yaw,move,int(v.dead),
                pad.lx,pad.ly,pad.rx,unsigned(pad.buttons));
        }
        if (player.done()) break;
        if (!game.tick_pad(pad)) {
            PlayerCameraPOV pov;
            game.player_view(pov,why);
            throw std::runtime_error("tick stopped: " + why);
        }
    }
    if (w.kismet()) for (const auto& cls : w.kismet()->stops())
        for (const auto& reason : cls.second) std::fprintf(stderr,"stop %d %s %s\n",
            reason.second,cls.first.c_str(),reason.first.c_str());
    if (!player.failure.empty()) std::fprintf(stderr,"%s\n",player.failure.c_str());
    for (const auto& name : report.moved) std::fprintf(stderr,"moved %s\n",name.c_str());
    return report.failed(player) ? 1 : 0;
} catch (const std::exception& e) {
    std::fprintf(stderr,"%s\n",e.what());
    return 1;
}
