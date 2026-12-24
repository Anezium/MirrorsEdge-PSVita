// Every action that the PC sends to its targets (USequenceAction::Activated, 0x00e12820) reaches them: each map of the
// game alone, each action fired once, and each target that owns a handler must have run it.
// ME_KISMET_MAPS names the maps, separated by commas. ME_CAMPAIGN_PLAIN holds their packages.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/actor_collision.h"
#include "core/animtree.h"
#include "core/instance.h"
#include "core/kismet.h"
#include "core/me_campaign.h"
#include "core/me_parkour.h"
#include "core/me_runtime.h"
#include "core/me_sp01.h"
#include "core/me_training.h"
#include "core/me_world.h"
#include "core/natives_engine.h"
#include "core/package.h"
#include "core/vm.h"
#include "core/world.h"
#include "test.h"

using namespace amr;

namespace {

const std::vector<std::string> kActions{
    "Engine.SeqAct_Toggle", "Engine.SeqAct_SetSkeletalMesh", "Engine.SeqAct_SetParticleSysParam",
    "Engine.SeqAct_PlayFaceFXAnim", "Engine.SeqAct_ForceFeedback", "TdGame.SeqAct_TdPlayerFail",
    "TdGame.SeqAct_TdDisableReactionTime", "TdGame.SeqAct_TdEnableReactionTime", "TdGame.SeqAct_TdPauseTimer",
    "TdGame.SeqAct_TdFallOnBack", "TdGame.SeqAct_SetHeliSpeed", "TdGame.SeqAct_AISetSniperBlindAimSpot"};

std::string handler_of(const Object* op) {
    const auto name = names().str(op->cls->name);
    return "On" + name.substr(name.find('_') + 1);
}

// Runs of `handler` on `target` that the trace has from line `from` on.
size_t runs(const Kismet& k, size_t from, const std::string& handler, const Object* target) {
    size_t n = 0, i = 0;
    const std::string want = " handler " + handler + " " + target->path();
    for (const auto& line : k.trace_lines()) {
        const auto& text = line.second;
        if (i++ >= from && text.size() >= want.size() && text.compare(text.size() - want.size(), want.size(), want) == 0) ++n;
    }
    return n;
}

struct Count { int actions = 0, linked = 0, ran = 0; std::map<std::string, int> types; };

void one_map(const std::string& map, const std::string& data, const std::string& plain, std::map<std::string, Count>& counts) {
    MeRuntime rt;
    std::string why;
    auto wanted = campaign::chapter_packages(campaign::chapter_for_map("Escape_p")->zones.front());
    wanted.resize(8);  // the scripts and the start-up package
    wanted.push_back(map);
    for (const auto& name : wanted) {
        auto p = Package::load_file(plain + "/" + name + ".upk", Package::Mode::kStream, &why);
        if (!p) p = Package::load_file(data + "/plain/" + name + ".upk", Package::Mode::kStream, &why);
        if (!p) throw std::runtime_error(name + ": " + why);
        rt.linker.add_package(std::move(p));
    }
    rt.linker.link();
    if (!load_pc_config(data + "/game", "INT", &rt.config, &why)) throw std::runtime_error(why);
    instantiate_all(rt.linker, &rt.instances, [&] { rt.applied = apply_config(rt.linker, rt.config, rt.config); });
    (void)take_native_export_errors();  // a map alone misses the meshes and sounds of its neighbours
    rt.vm = std::make_unique<Vm>(rt.linker);
    rt.vm->register_core_natives();
    World world(rt.linker, *rt.vm);
    rt.vm->world = &world;
    if (!world.adopt_levels({map}, &why)) throw std::runtime_error(map + ": " + why);
    register_kismet_natives(*rt.vm, world);
    world.register_natives();
    register_engine_actor_natives(*rt.vm, world);
    register_anim_natives(*rt.vm, world);
    register_me_pc_startup_natives(*rt.vm);
    register_me_gameplay_natives(*rt.vm);
    register_me_player_natives(*rt.vm);
    register_me_parkour_natives(world, *rt.vm);
    auto& kismet = *world.kismet();
    kismet.set_trace(true);
    for (const auto& type : kActions) {
        auto* cls = rt.linker.find_class(type.c_str());
        CHECK(cls);
        for (auto* op : rt.linker.objects()) {
            if (!op || op->cls != cls || !op->props || !op->package || op->package->name() != map) continue;
            auto& c = counts[type];
            ++c.actions;
            const auto handler = names().make(handler_of(op));
            std::vector<Object*> targets;
            for (auto* target : kismet.linked_object_values(op, "Target"))
                if (target && world.is_live(target) && rt.vm->find_function(target, handler)) targets.push_back(target);
            if (targets.empty()) continue;
            const size_t from = kismet.trace_lines().size();
            kismet.activate_input(op, 0);
            for (auto* target : targets) {
                ++c.linked;
                const bool ran = runs(kismet, from, handler_of(op), target) > 0;
                c.ran += ran;
                if (ran) ++c.types[target->cls->path()];
                else std::printf("    %s %s did not reach %s\n", map.c_str(), op->path().c_str(), target->path().c_str());
            }
        }
    }
    for (const auto& e : world.event_errors()) std::printf("    %s error %s\n", map.c_str(), e.first.c_str());
    for (const auto& n : rt.vm->missing_natives()) std::printf("    %s missing %s\n", map.c_str(), n.c_str());
    CHECK(world.event_errors().empty());
}

}  // namespace

TEST(me_kismet_each_linked_target_runs_its_handler) {
    const char *data = std::getenv("ME_SP01_DATA"), *plain = std::getenv("ME_CAMPAIGN_PLAIN"), *maps = std::getenv("ME_KISMET_MAPS");
    if (!data || !plain) {
        amrtest::skip("requires ME_SP01_DATA and ME_CAMPAIGN_PLAIN");
        return;
    }
    std::map<std::string, Count> counts;
    std::istringstream list(maps ? maps : "Escape_Off-R1_Spt,Escape_R1_Spt,Edge_Pt1_Spt");
    for (std::string map; std::getline(list, map, ',');) one_map(map, data, plain, counts);
    for (const auto& [type, c] : counts) {
        std::printf("    COUNT %s actions %d linked %d ran %d", type.c_str(), c.actions, c.linked, c.ran);
        for (const auto& [target, n] : c.types) std::printf(" %s=%d", target.c_str(), n);
        std::printf("\n");
        CHECK_EQ(c.ran, c.linked);
    }
}
