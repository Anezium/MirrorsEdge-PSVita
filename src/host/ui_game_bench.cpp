// What the interface asks about the game around it, the player, the level and the load that is on its way, for
// tools/ui_tree_bench/game.py. The natives are called as a script calls them.

#include <cstdio>
#include <cstring>

#include "core/linker.h"
#include "core/me_world.h"
#include "core/ui/base.h"
#include "host/ui_widget_bench.h"

namespace amr {
namespace {

void hear(Vm& vm, Frame& f, Object*, uint8_t*) {
    const bool accessing = vm.get_bool(f);
    const int type = vm.get_byte(f);
    vm.finish(f);
    std::printf("heard\t%d\t%d\n", int(accessing), type);
}

}  // namespace

int ui_game_bench(Linker& linker, uint32_t seed, int count) {
    Vm vm(linker);
    vm.register_core_natives();
    World world(linker, vm);
    ui::Runtime runtime(world, vm);
    std::string error;
    if (!runtime.bind_layout(&error)) return std::fprintf(stderr, "%s\n", error.c_str()), 1;
    ui::add_base(runtime);
    const auto dice = [&](uint32_t sides) {
        seed = seed * 1664525u + 1013904223u;
        return (seed >> 8) % sides;
    };
    const auto make = [&](const char* type, const char* name) { return vm.new_object(linker.find_class(type), nullptr, names().make(name)); };
    // The script of the head-up display is replaced by one that only writes down what it is given.
    auto* notify = static_cast<Function*>(linker.find("TdGame.TdHUD.NotifyDiskAccess", "Function"));
    if (!notify) return std::fprintf(stderr, "no NotifyDiskAccess\n"), 1;
    notify->func_flags |= FUNC_Native;
    notify->script.clear();
    if (!vm.register_native("TdGame.TdHUD.NotifyDiskAccess", hear)) return std::fprintf(stderr, "NotifyDiskAccess is not replaced\n"), 1;

    auto* client = runtime.client = make("TdGame.TdGameUISceneClient", "Client");
    auto* scene = vm.new_object(linker.find_class("TdGame.TdUIScene_LoadIndicator"), client, names().make("Scene"));
    auto* widget = vm.new_object(linker.find_class("TdGame.TdUIObject"), scene, names().make("Widget"));
    auto* player = make("Engine.LocalPlayer", "Player");
    auto* controller = make("TdGame.TdPlayerController", "Controller");
    auto* hud = make("TdGame.TdHUD", "HUD");
    auto* level = make("Engine.LevelStreamingKismet", "Level");
    auto* info = linker.find("Engine.Default__WorldInfo");  // the one that every program has
    world.set_object(controller, "myHUD", hud);
    const auto who = [&](Object* o) { return !o ? "none" : o == controller ? "controller" : o == info ? "info" : "other"; };
    const auto asked = [&](const char* what, Object* o, const char* function, const int* index) {
        Object* answer = nullptr;
        const bool ran = world.event_parms(o, function, [&](Function* fn, uint8_t* parms) {
            if (index) std::memcpy(parms + fn->own_props[0]->offset, index, sizeof *index);
        }, [&](Function* fn, const uint8_t* parms) {
            for (auto* p : fn->own_props)
                if (p->prop_flags & CPF_ReturnParm) std::memcpy(&answer, parms + p->offset, sizeof answer);
        });
        std::printf("answer\t%s\t%s\n", what, ran ? who(answer) : "failed");
    };
    for (int n = 0; n < count; ++n) {
        const bool world_there = n >= count / 3;  // the first third has no level
        if (world_there && !world.world_info()) {
            info->flags &= ~uint64_t(RF_ClassDefaultObject);
            if (!world.adopt_levels({info->package->name()}, &error) || world.world_info() != info)
                return std::fprintf(stderr, "no level %s\n", error.c_str()), 1;
            auto& list = *reinterpret_cast<ScriptArray*>(const_cast<uint8_t*>(apt::property(info, "StreamingLevels").data));
            array_resize(list, 1, sizeof(Object*));
            std::memcpy(list.data, &level, sizeof level);
        }
        const bool wanted = dice(4) != 0, load = dice(3) == 0, unload = dice(3) == 0, visible = dice(4) != 0;
        world.set_bool(level, "bShouldBeLoaded", wanted);
        world.set_bool(level, "bHasLoadRequestPending", load);
        world.set_bool(level, "bHasUnloadRequestPending", unload);
        world.set_bool(level, "bIsVisible", visible);
        const bool is_loading = dice(4) != 0, has_controller = dice(4) != 0, has_actor = dice(4) != 0, has_player = dice(4) != 0;
        world.set_bool(scene, "bIsLoadingLevel", is_loading);
        world.set_object(scene, "PlayerController", has_controller ? controller : nullptr);
        world.set_object(player, "Actor", has_actor ? controller : nullptr);
        world.set_object(scene, "PlayerOwner", has_player ? player : nullptr);
        runtime.impl().player = has_player ? player : nullptr;
        const int index = int(dice(4)) - 2;
        std::printf("round\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\n", int(world_there), int(wanted), int(load), int(unload), int(visible),
                    int(is_loading), int(has_controller), int(has_actor), int(has_player), index);
        me_tick_load_indicator(world, scene);
        std::printf("ticked\n");
        asked("scene player", scene, "GetTdPlayerController", &index);
        const int first = index > 0 ? 0 : index;  // the PC reads beside its list for a widget and a player that is not there
        asked("widget player", widget, "GetTdPlayerController", &first);
        asked("scene level", scene, "GetWorldInfo", nullptr);
        asked("widget level", widget, "GetWorldInfo", nullptr);
        const bool moved = dice(2) != 0, inside = dice(4) != 0;
        world.set_bool(scene, "bUpdateScenePositions", moved);
        world.set_bool(scene, "bRefreshStringFormatting", false);
        world.set_object(widget, "OwnerScene", inside ? scene : nullptr);
        world.event(widget, "RequestFormattingUpdate");
        std::printf("marks\t%d\t%d\t%d\t%d\n", int(moved), int(inside), int(ui::faces_resolved(runtime, scene, ui::Left)),
                    int(world.get_bool(scene, "bRefreshStringFormatting")));
    }
    return 0;
}

}  // namespace amr
