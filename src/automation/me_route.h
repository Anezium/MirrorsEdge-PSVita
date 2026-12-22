#pragma once
#include "core/particle_source.h"
#include "automation/report.h"
#include "automation/stream_watch.h"
#include "core/kismet.h"
#include <fstream>
#ifdef ME_VITA
#include <malloc.h>
#include <psp2/kernel/sysmem.h>
#elif defined(__APPLE__)
#include <mach/mach.h>
#else
#include <unistd.h>
#endif
#include "core/player.h"
#include "vita/me_sp01_vita.h"

namespace amr::vita {
inline route::View observe(Sp01VitaSession& game) {
    auto& w = game.story().scene.world;
    auto* pc = w.local_player()->controller();
    auto* pawn = w.get_object(pc, "Pawn");
    const bool live = pawn && w.is_live(pawn);
    const auto p = live ? w.get_vec(pawn,"Location") : Vec3{};
    return {p.x,p.y,p.z,w.get_rot(pc,"Rotation").yaw,live ? w.get_byte(pawn,"MovementState") : 0,
            !live || apt::property(pawn,"Health").as<int>(PropKind::Int) <= 0,game.story().active_checkpoint()};
}

inline PadSample controls(route::Pad p) {
    PadSample pad{};
    pad.dt = 1.f/30;
    pad.lx = p.lx;
    pad.ly = p.ly;
    pad.rx = p.rx;
    pad.ry = p.ry;
    switch (p.key) {
        case route::Key::Jump: pad.buttons = MeL1; break;
        case route::Key::Slide: pad.buttons = MeL2; break;
        case route::Key::Use: pad.buttons = MeCross; break;
        case route::Key::Attack: pad.buttons = MeSquare; break;
        case route::Key::None: break;
    }
    return pad;
}
// Session invokes this observer after its own checkpoint and HUD handlers.
// Credit only the calls that have a dispatch path in this live session.
// Keep the original Kismet stops intact for diagnostics.
using ActionTrace = void (*)(const route::Report&,Sp01VitaSession&,Object*,int);
inline void watch_actions(route::Report& r, Sp01VitaSession& game, ActionTrace trace = nullptr,
                          StreamWatch* watch = nullptr) {
    game.story().set_action_observer([&r,&game,trace,watch](Object* op, int pin) {
        if (watch) watch->action(game, op, pin);
        auto& world = game.story().scene.world;
        const auto cls = op->cls->path();
        if (trace) trace(r,game,op,pin);
        if ((cls == "TdGame.SeqAct_TdCheckpoint" && op->package == world.world_info()->package) ||
            (cls == "TdGame.SeqAct_TdLevelCompleted" && pin == 0 && op->package == world.world_info()->package) ||
            ((cls == "TdGame.SeqAct_TdDisablePlayerInput" || cls == "TdGame.SeqAct_TdEnablePlayerInput") &&
             game.story().hud() && op->props) ||
            (cls == "TdGame.SeqAct_TdAIPlayAnimation" &&
             (apt::is_a(op,"SeqAct_Latent") || world.get_bool(op,"bLatentExecution"))))
            ++r.dispatched[cls];
    });
}

inline void census(route::Report& r, Sp01VitaSession& game) {
    auto& w = game.story().scene.world;
    r.actors = r.enemies = r.scripts = r.actions = 0;
    for (auto* a : w.actors()) {
        if (!w.is_live(a)) continue;
        ++r.actors;
        if (apt::is_a(a,"TdBotPawn") && apt::property(a,"Health").as<int>(PropKind::Int)>0) ++r.enemies;
        if (!apt::is_a(a,"InterpActor") && !apt::is_a(a,"TdDoor")) continue;
        auto* component = apt::property(a,"StaticMeshComponent").object();
        auto* mesh = apt::property(component,"StaticMesh").object();
        const auto pos = w.get_vec(a,"Location");
        const auto rot = w.get_rot(a,"Rotation");
        const auto path = a->path();
        r.track(path,path + (mesh ? mesh->path() : ""),
                {pos.x,pos.y,pos.z,float(rot.pitch),float(rot.yaw),float(rot.roll)});
    }
    for (const auto& e : w.event_errors()) r.scripts += e.second;
    r.natives = int(w.vm().missing_natives().size());
    if (w.kismet()) r.action_counts(w.kismet()->stops());
    const auto& stats = game.story().streaming->stats();
    r.streaming = stats.failed + stats.tags_failed;
#ifdef ME_VITA
    SceKernelFreeMemorySizeInfo mem{};
    mem.size = sizeof mem;
    if (sceKernelGetFreeMemorySize(&mem) == 0) r.cdram = mem.size_cdram;
    r.memory = r.heap = mallinfo().uordblks;
#elif defined(__APPLE__)
    mach_task_basic_info_data_t info{};
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO,
                  reinterpret_cast<task_info_t>(&info), &count) == KERN_SUCCESS)
        r.memory = info.resident_size;
#else
    std::ifstream status("/proc/self/statm");
    long long pages;
    long long total;
    if (status >> total >> pages) r.memory = pages * sysconf(_SC_PAGESIZE);
#endif
}

inline void record(route::Report& r, Sp01VitaSession& game, const route::View& v, const route::Player& p) {
    const bool changed = r.checkpoint(v.checkpoint) || r.zone != game.active_zone_index();
    r.zone = game.active_zone_index();
    const bool emit = changed || p.done() || v.dead != r.was_dead || !(r.frame % (60*r.hz));
    r.was_dead = v.dead;
    if (emit || !(r.frame%10)) census(r,game);
    if (emit) r.row(v,p,p.done());
    ++r.frame;
}
} // namespace amr::vita
