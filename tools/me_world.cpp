// Host gate for the supplied tutorial: distinguish adoption from actual login.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <unordered_set>

#include "core/kismet.h"
#include "core/me_placement.h"
#include "core/me_runtime.h"
#include "core/me_world.h"
#include "core/scene_binding.h"
#include "core/skelmesh.h"
#include "vita/scene_file.h"

namespace {
using namespace amr;
void require(bool ok, const std::string& why) {
    if (!ok) throw std::runtime_error(why);
}

void check_rotation(Vm& vm) {
    auto* base = vm.linker().find_class("Core.Object");
    auto* fn = base ? vm.find_function(base->cdo, names().make("QuatFromRotator")) : nullptr;
    auto* input = fn ? fn->find_prop(names().make("A")) : nullptr;
    require(input && input->size() == sizeof(Rot3) && fn->return_prop &&
            fn->return_prop->size() == sizeof(Quat), "unexpected rotator ABI");
    std::vector<uint8_t> args(size_t(fn->props_size));
    const Rot3 yaw{0, 16384, 0};
    std::memcpy(args.data() + input->offset, &yaw, sizeof yaw);
    vm.call(base->cdo, fn, args.data(), true);
    Quat q;
    std::memcpy(&q, args.data() + fn->return_prop->offset, sizeof q);
    const auto dir = quat_rotate(q, {1, 0, 0});
    require(std::abs(dir.x) < .0001f && std::abs(dir.y - 1.f) < .0001f && std::abs(dir.z) < .0001f,
            "PC rotation lost axis or handedness");
}

void check_world(MeWorld& session, const char* scene_path) {
    auto& world = session.world;
    std::string why;
    vita::SceneData scene;
    require(vita::load_scene_file(scene_path, &scene, &why), why);
    const auto states = sync_scene_bindings(scene.bindings, world, nullptr);
    const auto resolved = std::count_if(states.begin(), states.end(), [](auto& s) { return s.resolved; });
    const auto visible = std::count_if(states.begin(), states.end(), [](auto& s) { return s.visible; });
    Object* start = nullptr;
    int checkpoints = 0;
    std::unordered_set<std::string> movers;
    std::unordered_set<Object*> inherited;
    for (auto* a : world.actors()) {
        if (a->cls->name == names().make("TdCheckpoint")) start = a;
        if (a->cls->name == names().make("TdTutorialCheckpoint")) ++checkpoints;
        if (a->cls->name == names().make("InterpActor")) {
            movers.insert(a->path());
            if (auto* child = me_inherited_mesh(a)) inherited.insert(child);
        }
    }
    std::printf("world levels=%zu actors=%zu checkpoints=%d resolved=%td visible=%td "
                "collision=%zu triggers=%zu\n", session.levels().size(), world.actors().size(),
                checkpoints, resolved, visible, session.collision.stats().triangles,
                session.volumes.stats().triangles);
    require(start && world.actors().size() == 3744 && checkpoints == 159, "incomplete actor route");
    require(movers.size() == 29 && inherited.size() == 8, "unexpected SP00 InterpActor census");
    for (const auto& binding : scene.bindings)
        require(movers.erase(binding.actor) == 1, "duplicate or unplaced binding: " + binding.actor);
    require(movers.empty() && resolved == 29 && visible == 28, "unresolved or hidden binding mismatch");
    require(session.volumes.stats().triangles == 744 && session.collision.size() == 7, "ALC3 coverage");
    Vec3 point = world.get_vec(start, "Location");
    const auto floor = session.collision.trace({point.x,point.y,point.z+100},
                                               {point.x,point.y,point.z-500}, {}, nullptr, .7f);
    require(floor.hit && floor.actor && floor.actor->path() ==
            "Tutorial_p.TheWorld.PersistentLevel.StaticMeshActor_162" &&
            std::abs(floor.location.z - 5760.f) < .1f && floor.normal.z > .99f,
            "unexpected blocking floor under the authored checkpoint");
    std::printf("floor=%.2f normal=%.3f actor=%s\n", floor.location.z, floor.normal.z,
                floor.actor ? floor.actor->path().c_str() : "BSP");
}
}  // namespace

int main(int argc, char** argv) try {
    if ((argc != 4 && argc != 5) || (argc == 5 && std::strcmp(argv[4], "--play"))) {
        std::fprintf(stderr, "usage: me_world <data> <ALC3 dir> <scene.vsc> [--play]\n");
        return 2;
    }
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    MeRuntime runtime;
    if (!runtime.boot(argv[1], "FRA", [](const auto& s) { std::puts(s.c_str()); },
                      MeRuntime::Use::OfflineCook)) return 1;
    MeWorld session(runtime);
    std::string why;
    require(session.prepare(argv[2], why), why);
    for (const auto& pkg : runtime.linker.packages()) require(pkg->released(), "package bytes retained");
    check_world(session, argv[3]);
    check_rotation(*runtime.vm);
    auto& world = session.world;
    auto& k = *world.kismet();
    const bool play = argc == 5;
    GameStartup game;
    if (play) {
        k.set_trace(true);
        game = session.start();
        for (const auto& line : game.steps) std::printf("startup %s\n", line.c_str());
        if (!game.error.empty()) std::printf("startup error: %s\n", game.error.c_str());
        if (game.pawn && game.player_controller && game.error.empty())
            for (int i = 0; i < 60; ++i) world.tick(1.f/60);
    } else {
        require(k.initialize(session.levels(), &why), why);
    }
    const auto& stats = runtime.vm->stats();
    std::printf("Kismet sequences=%zu events=%zu activations=%d frame=%d VM calls=%llu steps=%llu "
                "errors=%zu missing=%zu\n", k.sequences().size(), k.events().size(), k.activations(),
                k.frame(), (unsigned long long)stats.calls, (unsigned long long)stats.steps,
                world.event_errors().size(), runtime.vm->missing_natives().size());
    for (const auto& e : world.event_errors()) std::printf("event %dx %s\n", e.second, e.first.c_str());
    for (const auto& name : runtime.vm->missing_natives()) std::printf("missing %s\n", name.c_str());
    // The level graph contains both Engine SeqEvent_* (127) and Td SeqEvt_* (104).
    const auto td_events = std::count_if(k.events().begin(), k.events().end(), [](const auto* event) {
        return names().str(event->cls->name).compare(0, 7, "SeqEvt_") == 0;
    });
    require(k.root_sequence() && k.events().size() == 231 && td_events == 104 && k.sequences().size() == 35,
            "Kismet graph incomplete");
    require(world.event_errors().empty() && runtime.vm->missing_natives().empty(), "script execution incomplete");
    if (play) require(game.error.empty() && game.pawn && game.player_controller && game.player_input &&
                      k.activations() && k.frame() >= 60, "tutorial did not reach player tick");
    return 0;
} catch (const amr::VmError& e) {
    std::fprintf(stderr, "me_world VM: %s\n", e.message.c_str());
    return 1;
} catch (const std::exception& e) {
    std::fprintf(stderr, "me_world: %s\n", e.what());
    return 1;
}
