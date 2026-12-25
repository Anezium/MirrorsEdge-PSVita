#pragma once
#include "automation/me_tutorial_route.h"
#include "automation/present.h"
#include "core/card_writer.h"
#include "core/vita_paths.h"
#include <psp2/display.h>
#include <psp2/gxm.h>

namespace amr::vita {
class VitaRoute {
    std::unique_ptr<FILE,decltype(&std::fclose)> output;
    route::Player player;
    StreamWatch* signals = nullptr;
    MeReport report;
    TutorialEyes eyes;
    int limit;
    bool timed = false;
    bool pictures = false;
    int picture_ticks = 0;  // tick_pictures.flag: one picture each time so many ticks have passed
    SkipButton skip;
    std::string capture;
    std::set<std::string> photographed;
public:
    // The rows go to the card on its own thread, each one at once. `inline_rows`: the game waits for the card, as before.
    VitaRoute(const std::vector<route::Step>& steps, const std::string& start, int frames, bool inline_rows)
        : output(inline_rows ? std::fopen(AMR_VITA_DATA_ROOT "/flight.tsv","w")
                             : open_card_log(AMR_VITA_DATA_ROOT "/flight.tsv","w",false),std::fclose),
          player(steps,30,start),
          report(output.get(),30,steps,start), limit(frames) {
        // Reading back the display queue and writing a PPM stalls the timed route.
        if (auto* flag = std::fopen(AMR_VITA_DATA_ROOT "/flight-pictures.flag", "rb")) {
            pictures = true;
            std::fclose(flag);
        }
        // Two runs of one route give pictures of the same ticks. Leave the second after each one out of a timing.
        if (auto* flag = std::fopen(AMR_VITA_DATA_ROOT "/tick_pictures.flag", "rb")) {
            picture_ticks = 150;
            std::fclose(flag);
        }
        route_active = true;
    }
    ~VitaRoute() { route_active = false; }
    void observe_actions(Sp01VitaSession& game, StreamWatch& watch) {
        signals = &watch;
        watch_actions(report,game,nullptr,&watch);
    }
    void observe_actions(MeWorld&) { TutorialEyes::credit(report); }
    bool done() const { return timed || player.done(); }
    // Closes the table: only then is it known that every row is on the card.
    bool passed() {
        const bool sound = output && !std::ferror(output.get());
        const bool written = output && !std::fclose(output.release());
        return !report.failed(player,timed) && capture.empty() && sound && written;
    }
    std::string left_out() const { return report.left_out_line(); }
    PadSample next(Sp01VitaSession& game) {
        if (game.story().awaits_levels()) {  // no game time passes, so the route does not move on
            PadSample idle{};
            idle.dt = 1.f / 30;
            return idle;
        }
        const auto v = observe(game,player.needs_film(),player.needs_foe());
        const auto input = signals->drive(game, player, v);
        skip.update(game,input.key);
        auto pad = controls(input);
        if (report.zone != game.active_zone_index()) {
            if (report.zone >= 0) {
                report.gap = route_gap.load();
                report.count_ms = 0;  // the counts of the last row, again
                report.row(v,player,false);
            }
            route_gap = 0;
        }
        finish(game,v);
        return pad;
    }
    // The menus have asked for another map, and the world goes away after this: the last tick of the route, and its last row.
    void leave(Sp01VitaSession& game, const MeMenuOrder& order) {
        auto v = observe(game,player.needs_film());
        v.complete |= chapter_over(game.story().scene.world,order);
        signals->drive(game, player, v);
        finish(game,v);
        if (!done()) report.row(v,player,true);  // in the middle of the route: "fail"
    }
    // The training is one zone, with every level in memory.
    PadSample next(MeWorld& game) {
        const auto v = eyes.observe(game);
        const auto input = player.tick(v,[&](const std::string& name) { return TutorialEyes::ready(game,name); });
        if (skip.released(input.key)) TutorialEyes::press_select(game);
        finish(game,v);
        return controls(input);
    }
    bool pending() const { return !capture.empty(); }
private:
    template<class Session>
    void finish(Session& game, const route::View& v) {
        report.gap = route_gap.load();
        if (pictures && !v.checkpoint.empty() && photographed.insert(v.checkpoint).second) {
            if (v.checkpoint.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-")
                != std::string::npos) throw std::runtime_error("invalid capture name");
            capture = AMR_VITA_DATA_ROOT "/flight-" + v.checkpoint + ".ppm";
        }
        if (picture_ticks && capture.empty() && report.frame && report.frame % picture_ticks == 0)
            capture = AMR_VITA_DATA_ROOT "/flight-tick" + std::to_string(report.frame) + ".ppm";
        timed = limit && report.frame >= limit;
        record(report,game,v,player,timed);
    }
public:
    // Called after the render job has joined, with no pending writer.
    void screenshot() {
        sceGxmDisplayQueueFinish();
        SceDisplayFrameBuf fb{};
        fb.size = sizeof fb;
        if (sceDisplayGetFrameBuf(&fb,SCE_DISPLAY_SETBUF_IMMEDIATE) < 0 || !fb.base ||
            fb.pixelformat != SCE_DISPLAY_PIXELFORMAT_A8B8G8R8 || fb.width != 960 || fb.height != 544 ||
            fb.pitch < fb.width) throw std::runtime_error("cannot read route frame");
        auto* file = std::fopen(capture.c_str(),"wb");
        if (!file) throw std::runtime_error("cannot create route screenshot");
        std::setvbuf(file,nullptr,_IOFBF,64*1024);
        std::fprintf(file,"P6\n960 544\n255\n");
        uint8_t rgb[960*3];
        for (unsigned y=0; y<544; ++y) {
            auto* src = static_cast<const uint8_t*>(fb.base) + y*fb.pitch*4;
            for (unsigned x=0; x<960; ++x) std::memcpy(rgb+3*x,src+4*x,3);
            if (std::fwrite(rgb,1,sizeof rgb,file) != sizeof rgb) break;
        }
        const bool error = std::ferror(file);
        if (std::fclose(file) || error) throw std::runtime_error("short screenshot");
        capture.clear();
    }
};
} // namespace amr::vita
