#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iostream>
#include <set>
#include <stdexcept>

#include "core/audio_runtime.h"
#include "core/body_blob.h"
#include "core/kismet.h"
#include "core/me_sp01.h"
#include "core/perf.h"
#include "core/scene_binding.h"
#include "vita/scene_file.h"

namespace {
using namespace amr;

void check(bool ok, const std::string& why) {
    if (!ok) throw std::runtime_error(why);
}

void report(World& w) {
    auto& vm = w.vm();
    const auto& s = vm.stats();
    auto& k = *w.kismet();
    std::cout << "frame=" << k.frame() << " activations=" << k.activations()
              << " sequences=" << k.sequences().size() << " events=" << k.events().size()
              << " calls=" << s.calls << " native_calls=" << s.native_calls << " steps=" << s.steps
              << " errors=" << w.event_errors().size() << " missing=" << vm.missing_natives().size() << '\n';
    for (const auto& e : w.event_errors()) std::cout << "event " << e.second << "x " << e.first << '\n';
    for (const auto& path : vm.missing_natives()) std::cout << "missing " << path << '\n';
}

void clean(World& w) {
    if (auto errors = take_native_export_errors(); !errors.empty()) throw std::runtime_error(errors.front());
    if (w.event_errors().empty() && w.vm().missing_natives().empty()) return;
    report(w);
    throw std::runtime_error("incomplete VM execution");
}

void check_transfer(const sp01::Session& session, const sp01::Levels& initial,
                    const sp01::Levels& first, const sp01::Levels& last) {
    using Set = std::set<std::string>;
    Set live(initial.begin(), initial.end()), bridge;
    for (const auto& level : last)
        if (std::find(first.begin(), first.end(), level) != first.end()) bridge.insert(level);
    bool loading = false;
    for (const auto& ev : session.changes) {
        if (!ev.loaded) {
            check(!loading && !bridge.count(ev.package) && live.erase(ev.package), "invalid stream-out");
        } else if (!live.count(ev.package)) {
            if (!loading) {
                check(live == bridge && live.size() == 10, "Pt2 opened before Pt1 retirement");
                std::cout << "bridge=" << live.size() << " first_load_frame=" << ev.frame << '\n';
                loading = true;
            }
            live.insert(ev.package);
        }
    }
    check(loading && live == Set(last.begin(), last.end()), "incorrect stream delta");
    const std::vector<std::pair<int, int>> pins{{1298, 0}, {1279, 1}, {1274, 0}, {1280, 1}, {1278, 0}};
    auto it = session.actions.begin();
    for (const auto& pin : pins) {
        it = std::find(it, session.actions.end(), pin);
        check(it != session.actions.end(), "missing or out-of-order action #" + std::to_string(pin.first));
        ++it;
    }
    check(session.active_checkpoint() == "News_Chopper", "checkpoint action did not advance");
}

void trace_calls(Linker& linker) {
    size_t distinct = 0;
    uint64_t checkpoint_calls = 0;
    for (const auto& row : perf::natives) {
        auto* obj = linker.find(row.path, "Function");
        if (!obj || obj->kind != ObjKind::Function) continue;
        const bool native = (static_cast<Function*>(obj)->func_flags & FUNC_Native) != 0;
        distinct += native;
        if (row.path == "TdGame.TdCheckpointManager.FindCurrentCheckpoint") checkpoint_calls += row.calls;
        if (row.path.compare(0, 7, "TdGame.") == 0 && (native || row.path == "TdGame.TdAIManager.Tick"))
            std::cout << (native ? "native " : "script ") << row.path << " " << row.calls << '\n';
    }
    std::cout << "profiled_native_functions=" << distinct << '\n';
    check(checkpoint_calls > 0, "story bytecode bypassed FindCurrentCheckpoint");
}

void position(World& w, Object* pawn, const char* label) {
    const auto p = w.get_vec(pawn, "Location");
    std::printf("%s xyz=%.3f,%.3f,%.3f state=%d physics=%d\n", label, p.x, p.y, p.z,
                w.get_byte(pawn, "MovementState"), w.get_byte(pawn, "Physics"));
}
}  // namespace

int main(int argc, char** argv) try {
    if (argc < 3 || argc > 4) {
        std::cerr << "usage: me_sp01_play <data root> <stage> [FRA|INT]\n";
        return 2;
    }
    std::cout << std::unitbuf;
    const std::string root = argv[2];
    const std::string language = argc == 4 ? argv[3] : "FRA";
    check(language == "FRA" || language == "INT", "expected FRA or INT");
    const auto levels = sp01::read_levels(root + "/zone0.levels");
    MeRuntime rt;
    const auto before = body_blob_counters();
    sp01::boot(rt, argv[1], root + "/plain", levels, language);
    const auto blobs = body_blob_delta(before);
    std::cout << "AMB1=" << blobs.used << " misses=" << blobs.misses << '\n';
    check(blobs.used == sp01::packages(levels).size() && blobs.misses.empty(), "incomplete AMB1 deployment");
    auto& lk = rt.linker;
    std::cout << "maps=" << levels.size() << " scripts=" << lk.stats().scripts_ok
              << " instances=" << rt.instances.objects << '\n';
    audio_set_options(AudioRuntimeOptions{root + "/audio/" + language});
    sp01::Session session(rt);
    session.prepare(levels, root);
    auto& w = session.scene.world;
    auto& k = *w.kismet();
    auto* audio = audio_instance(*rt.vm);
    check(audio && audio->ready(), audio ? audio->error() : "missing mixer");
    audio->set_capture(true);
    check(w.actors().size() == 4462 && session.streaming->stats().initial == 18 &&
          session.streaming->stats().levels == 23, "incomplete initial adoption");
    std::cout << "adopted=" << w.actors().size() << " stream=" << session.streaming->stats().initial
              << "/" << session.streaming->stats().levels << " graph=" << lk.memory_report().accounted() << '\n';
    vita::SceneData scene;
    std::string why;
    if (!vita::load_scene_file(root + "/scene/Edge_p.vsc", &scene, &why)) throw std::runtime_error(why);
    check(scene.triangle_count() == 938148 && scene.draws.size() == 4310 && scene.bindings.size() == 101,
          "unexpected Edge geometry");
    SceneBindingPlan plan(scene.bindings);
    perf::on = true;
    const auto game = session.start();
    for (const auto& step : game.steps) std::cout << "startup " << step << '\n';
    if (game.pawn) position(w, game.pawn, "spawn");
    if (game.player_start) std::cout << "start " << game.player_start->path() << '\n';
    for (const auto& row : perf::natives)
        if (row.path.find("Checkpoint") != std::string::npos || row.path.find("Cloth") != std::string::npos)
            std::cout << "native " << row.path << " " << row.calls << '\n';
    if (!game.error.empty()) std::cout << "startup error " << game.error << '\n';
    clean(w);
    check(game.error.empty() && game.game && game.game->cls == lk.find_class("TdGame.TdSPStoryGame") &&
          game.pawn && game.player_input && game.player_camera && game.player_controller &&
          w.get_object(game.player_controller, "Pawn") == game.pawn &&
          w.get_object(game.pawn, "Controller") == game.player_controller, "story login/possession failed");
    check(game.player_start == sp01::checkpoint(w, "Edge_Start"), "unexpected StartSpot");
    const auto spawn = w.get_vec(game.pawn, "Location");
    check(std::abs(spawn.x - 32206.53f) < .01f && std::abs(spawn.y + 4798.87f) < .01f &&
          std::abs(spawn.z - 15277.21f) < .01f, "wrong Edge_Start position");
    report(w);
    for (int i = 0; i < 90; ++i) {
        PadSample pad;
        pad.dt = 1.f / 60;
        if (i >= 60) pad.ly = 0;
        if (i >= 72 && i < 76) pad.buttons = MeL1;
        const int before = w.local_player()->ticks();
        const bool active = session.tick(pad);
        clean(w);
        check(active && w.local_player()->ticks() == before + 1, "pad did not reach PlayerTick");
        check(w.is_live(game.pawn) && w.get_object(game.player_controller, "Pawn") == game.pawn,
              "pawn changed during replay");
        if (i == 59 || i == 71 || i == 72 || i == 89) position(w, game.pawn, "pad");
    }
    report(w);
    const auto moved = w.get_vec(game.pawn, "Location");
    check(moved.x < spawn.x - 10 && moved.z > spawn.z + 20, "no stick displacement or jump");
    PlayerCameraPOV view;
    if (!session.player_view(view, why)) throw std::runtime_error(why);
    check(std::isfinite(view.location.x) && std::isfinite(view.location.y) && std::isfinite(view.location.z) &&
          view.fov > 0 && view.fov < 180, "invalid camera");
    const auto& bindings = plan.sync(w, nullptr);
    std::cout << "camera_fov=" << view.fov << " near=" << session.near_clip()
              << " resolved=" << std::count_if(bindings.begin(), bindings.end(), [](auto& b) { return b.resolved; })
              << " visible=" << std::count_if(bindings.begin(), bindings.end(), [](auto& b) { return b.visible; }) << '\n';
    check(std::all_of(bindings.begin(), bindings.end(), [](auto& b) { return b.resolved; }), "stale binding");
    // The runtime publishes decoder counters only when the mixer is flushed.
    audio->flush_output();
    const auto& mix = audio->stats();
    const auto& pcm = audio->mixer().captured();
    const auto nonzero = std::count_if(pcm.begin(), pcm.end(), [](int16_t s) { return s != 0; });
    std::cout << language << " assets=" << mix.assets << " frames=" << mix.frames << " requests=" << mix.requests
              << " IMA_blocks=" << mix.ima_blocks << " nonzero_samples=" << nonzero
              << " encoded_bytes=" << mix.encoded_bytes << " errors=" << mix.errors << '\n';
    check(mix.assets > 0 && mix.frames && mix.ima_blocks && nonzero && !mix.errors && !mix.output_failed,
          "audio playback failed");
    audio->set_capture(false);
    trace_calls(lk);
    const auto restored = [&](const char* name) {
        return sp01::restore_levels(w, sp01::checkpoint(w, name));
    };
    const auto z1 = restored("After_Intro"), z2 = restored("News_Chopper");
    size_t action = 0, change = 0;
    PadSample neutral;
    neutral.dt = 1.f / 60;
    auto until = [&](const sp01::Levels& want) {
        const auto matches = [&] {
            const auto got = session.streaming->loaded_levels();
            return std::is_permutation(got.begin(), got.end(), want.begin(), want.end());
        };
        for (int i = 0; i < 120 && !matches(); ++i) {
            check(session.tick(neutral), "player tick stopped during streaming");
            clean(w);
            if (session.streaming->stats().failed) break;
        }
        while (action < session.actions.size()) {
            const auto [id, pin] = session.actions[action++];
            std::cout << "pin " << id << ":" << pin << '\n';
        }
        while (change < session.changes.size()) {
            const auto& ev = session.changes[change++];
            std::cout << "stream " << ev.frame << " " << ev.package << " " << ev.loaded << "/" << ev.visible << '\n';
        }
        std::cout << "resident=" << session.streaming->loaded_levels().size()
                  << " actors=" << w.actors().size() << " checkpoint=" << session.active_checkpoint() << '\n';
        if (!matches()) {
            for (auto& line : session.streaming->log()) std::cerr << line << '\n';
        }
        check(matches() && !session.streaming->stats().failed && !session.streaming->stats().tags_failed,
              "Kismet did not reach checkpoint closure");
        for (const auto& name : want) check(session.scene.collision.level(name), name + ": missing collision");
        check(session.scene.collision.size() == want.size(), "stale level collision");
    };
    check(session.streaming->loaded_levels() == levels && session.active_checkpoint() == "Edge_Start",
          "initial replay changed levels");
    check(k.send_remote(names().make("IntroCS_Finished"), game.pawn), "no intro remote");
    until(z1);
    check(session.active_checkpoint() == "After_Intro", "intro checkpoint was not recorded");
    Object* trigger = nullptr;
    for (auto* obj : w.actors())
        if (obj && obj->package == w.world_info()->package && obj->export_index + 1 == 2000) trigger = obj;
    check(trigger && trigger->export_index + 1 == 2000, "missing Pt1 trigger");
    k.notify_touch(trigger, game.pawn, true);
    until(z2);
    check_transfer(session, levels, z1, z2);
    check(lk.stats().imports_unresolved == 0 && lk.errors().empty(), "stream link errors");
    check(session.scene.volumes.level("Edge_Pt2") && !session.scene.volumes.level("Edge_Pt1"),
          "movement triggers not replaced");
    auto expected = sp01::packages(z2);
    for (const auto& p : lk.packages()) {
        check(p && p->released(), "open stream package");
        const auto found = std::find(expected.begin(), expected.end(), p->name());
        check(found != expected.end(), "stale package: " + p->name());
        expected.erase(found);
    }
    check(expected.empty(), "missing resident package");
    size_t hidden = 0;
    for (const auto& name : z2) {
        if (std::find(z1.begin(), z1.end(), name) != z1.end()) continue;
        check(!session.streaming->level_visible(name), "unexpected visibility on Pt2 preload");
        ++hidden;
    }
    check(hidden == 5, "wrong Pt2 preload count");
    check(w.local_player()->ticks() == k.frame(), "streaming skipped player ticks");
    check(w.get_object(game.player_controller, "Pawn") == game.pawn && w.is_live(game.pawn),
          "lost player possession during streaming");
    audio->flush_output();
    check(!audio->stats().errors && !audio->stats().output_failed, "stream audio error");
    std::cout << "player_ticks=" << w.local_player()->ticks() << " Pt2_loaded_hidden=" << hidden << '\n';
    report(w);
    return 0;
} catch (const std::exception& e) {
    std::cerr << "me_sp01_play: " << e.what() << '\n';
    return 1;
}
