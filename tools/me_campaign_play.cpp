// Load one checkpoint of any story chapter, let it live, and list what the engine lacks.
//   me_campaign_play <data root> <chapter dir> <chapters.tsv> <chapter> <checkpoint> <seconds> [<census.tsv>]
// The chapter directory is the one of tools/me_campaign_survey.py: plain packages and the cooked
// collision of each zone. The player does nothing. One line for each problem:
//   <kind> <tab> <text> <tab> <times>
// With <census.tsv> it also writes every actor within 200 m, 6 times per second (me_census.h).
// Exit code 1 when the checkpoint did not start or did not last.
#include <algorithm>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <map>

#include "core/kismet.h"
#include "core/me_fade.h"
#include "core/me_sp01.h"
#include "me_census.h"

using namespace amr;
namespace fs = std::filesystem;

int main(int argc, char** argv) {
    if (argc != 7 && argc != 8) {
        std::fprintf(stderr, "usage: me_campaign_play <data root> <chapter dir> <chapters.tsv> <chapter> "
                             "<checkpoint> <seconds> [<census.tsv>]\n");
        return 2;
    }
    const fs::path root(argv[2]);
    const std::string point(argv[5]);
    const auto row = [](const char* kind, const std::string& text, int times = 1) {
        std::printf("%s\t%s\t%d\n", kind, text.c_str(), times);
    };
    std::string phase = "load";
    MeRuntime rt;
    std::unique_ptr<sp01::Session> session;
    int code = 0, tick = 0, covered = 0, longest = 0;
    try {
        std::ifstream table(argv[3]);
        if (!table) throw std::runtime_error(std::string("cannot read ") + argv[3]);
        campaign::add_chapters(table);
        const auto* spec = campaign::chapter_for_id(argv[4]);
        const auto* cp = spec ? spec->checkpoint(point) : nullptr;
        if (!cp) throw std::runtime_error("unknown chapter or checkpoint");
        // The prologue opens on a cutscene. Like on the console, every other checkpoint comes after it.
        const bool intro = !spec->intro_event.empty();
        const auto& levels = spec->zones.at(intro ? 0 : cp->zone);
        sp01::Levels zones;
        for (size_t i = 0; i < spec->provider_count(); ++i) {
            const auto dir = root / NameTable::lower(spec->id) / spec->provider_dir(i);
            zones.push_back(fs::exists(dir / "collision") ? dir.string() : "");
        }
        sp01::boot(rt, argv[1], (root / "plain").string(), levels, "INT");
        session = std::make_unique<sp01::Session>(rt);
        phase = "prepare";
        session->prepare(levels, root.string(), zones);
        phase = "start";
        const auto game = session->start();
        if (!game.error.empty()) throw std::runtime_error(game.error);
        if (!game.pawn) throw std::runtime_error("no player pawn");
        std::string why;
        // The session opens at the first checkpoint of the zone.
        phase = "checkpoint";
        if (intro && point != spec->default_checkpoint && !session->advance_to_playable_start(why))
            throw std::runtime_error(why);
        if (!(intro && point == spec->default_checkpoint) && !session->resume_checkpoint(point, why)) throw std::runtime_error(why);
        phase = "play";
        PadSample pad;
        pad.dt = 1.f / 30;
        const int ticks = 30 * std::atoi(argv[6]);
        std::unique_ptr<Census> census;
        if (argc == 8) census = std::make_unique<Census>(argv[7], 5, 20000.f);
        for (; tick < ticks; ++tick) {
            if (census) {
                PlayerCameraPOV view;
                session->player_view(view, why);
                auto& w = session->scene.world;
                const auto* player = w.local_player();
                census->observe(w, player && player->controller() ? w.get_object(player->controller(), "Pawn") : nullptr, view.rotation);
            }
            if (session->tick(pad)) {
                // The colour of a fade, or the white of a reload, over the whole picture.
                covered = me_screen_fade(session->scene.world).amount >= .99f ? covered + 1 : 0;
                longest = std::max(longest, covered);
                continue;
            }
            PlayerCameraPOV view;
            session->player_view(view, why);
            throw std::runtime_error("the game stopped: " + why);
        }
    } catch (const std::exception& e) {
        row("stopped", phase + (phase == "play" ? " second " + std::to_string(tick / 30) : "") + ": " + e.what());
        code = 1;
    }
    if (!session) return code;
    for (const auto& change : session->changes)
        std::fprintf(stderr, "stream frame=%d level=%s loaded=%d visible=%d actors=%zu\n",
                     change.frame, change.level.c_str(), change.loaded, change.visible, change.actors);
    const auto& w = session->scene.world;
    // No script of the story holds a colour for more than a few seconds.
    if (longest > 150) row("covered", covered == longest ? "no picture until the end" : "no picture for a time", longest);
    for (const auto& [text, times] : w.event_errors()) row("script", text, times);
    for (const auto& [function, what] : w.native_gaps()) row("gap", function + ": " + what);
    if (rt.vm) for (const auto& name : rt.vm->missing_natives()) row("native", name);
    if (session->scene.world.kismet())
        for (const auto& [cls, reasons] : session->scene.world.kismet()->stops())
            for (const auto& [why, times] : reasons) row("kismet", cls + ": " + why, times);
    if (session->streaming && session->streaming->stats().failed) 
        row("streaming", "failed level loads", session->streaming->stats().failed);
    return code;
}
