// Host inspection of the interface scenes of the player's own packages.
//   amr_me_ui <dir> reach <Package.Scene>...
// lists the classes of the objects of these scenes, every script function that
// can run in them, and every native function that these scripts can call.
//   amr_me_ui <dir> places <width> <height> <Package.Scene>...
// resolves the position of every widget. At 1280 720 it compares them with the
// ones that the editor of the PC game left in the packages.
//   amr_me_ui <dir> open <width> <height> <Package.Scene>...
// opens the scenes one above the other, runs their scripts, and lists the states,
// the focus, the native functions that are missing and the script errors.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "core/config.h"
#include "core/instance.h"
#include "core/linker.h"
#include "core/natives_engine.h"
#include "core/script.h"
#include "core/ui/base.h"
#include "core/vm.h"
#include "core/world.h"

using namespace amr;

namespace {

const char* const kCode[] = {"Core", "Engine", "GameFramework", "IpDrv", "Ts", "Tp", "Fp", "TdGame"};
const char* const kInterface[] = {"UI_Fonts_Final", "DefaultUISkin", "UI_Skins", "TdUIResources", "TdUI", "TdUI_FrontEnd",
                                  "TdUI_InGame", "TdUI_InGame_Tutorial", "TdUI_Options"};

bool under(const Object* object, const Object* top) {
    for (; object; object = object->outer)
        if (object == top) return true;
    return false;
}

Function* find_function(const Class* type, Name name) {
    for (; type; type = type->super_class())
        for (auto* field = type->children; field; field = field->next)
            if (field->kind == ObjKind::Function && field->name == name) return static_cast<Function*>(field);
    return nullptr;
}

int reach(Linker& linker, const std::vector<std::string>& scenes) {
    std::map<std::string, size_t> count;
    std::set<Class*> classes;
    for (const auto& path : scenes) {
        const Object* scene = linker.find(path);
        if (!scene) {
            std::fprintf(stderr, "no scene %s\n", path.c_str());
            return 1;
        }
        for (const Object* object : linker.objects())
            if (object && object->cls && under(object, scene)) {
                ++count[object->cls->path()];
                classes.insert(object->cls);
            }
    }
    // What is always there, whatever the scene.
    for (const char* path : {"TdGame.TdGameUISceneClient", "Engine.UIInteraction", "Engine.DataStoreClient"})
        if (auto* type = linker.find_class(path)) classes.insert(type);
    for (const auto& row : count) std::printf("class\t%s\t%zu\n", row.first.c_str(), row.second);

    std::vector<Function*> open;
    std::map<Function*, std::string> seen;  // with the first caller
    auto add = [&](Function* function, const std::string& from) {
        if (function && seen.emplace(function, from).second) open.push_back(function);
    };
    for (auto* type : classes)
        for (auto* base = type; base; base = base->super_class())
            for (auto* field = base->children; field; field = field->next)
                if (field->kind == ObjKind::Function) {
                    auto* function = static_cast<Function*>(field);
                    if (function->func_flags & FUNC_Event) add(function, "engine");
                }
    std::set<std::string> elsewhere;
    while (!open.empty()) {
        auto* function = open.back();
        open.pop_back();
        const std::string from = function->path();
        // A call by name can end in any class of the scenes.
        auto by_name = [&](Name name) {
            bool found = false;
            for (auto* type : classes)
                if (auto* target = find_function(type, name)) {
                    add(target, from);
                    found = true;
                }
            if (!found) elsewhere.insert(names().text(name.index));
        };
        ScriptVisitor visitor;
        visitor.on_virtual_call = [&](int32_t, Name name) { by_name(name); };
        visitor.on_function_ref = [&](int32_t, uint32_t id) {
            auto* target = linker.object(id);
            if (target && target->kind == ObjKind::Function) add(static_cast<Function*>(target), from);
        };
        // Delegates are set by the name of the function.
        visitor.on_name_ref = [&](int32_t, Name name) {
            for (auto* type : classes)
                if (auto* target = find_function(type, name)) add(target, from);
        };
        std::string error;
        if (!function->script.empty() && !walk_script(*function, visitor, &error)) {
            std::fprintf(stderr, "%s: %s\n", from.c_str(), error.c_str());
            return 1;
        }
    }
    std::map<std::string, std::string> natives, scripts;
    for (const auto& item : seen)
        (item.first->func_flags & FUNC_Native ? natives : scripts)[item.first->path()] = item.second;
    for (const auto& row : natives) std::printf("native\t%s\t%s\n", row.first.c_str(), row.second.c_str());
    for (const auto& row : scripts) std::printf("script\t%s\t%s\n", row.first.c_str(), row.second.c_str());
    for (const auto& name : elsewhere) std::printf("elsewhere\t%s\n", name.c_str());
    return 0;
}

// The copy has the children of its source in the same order.
void compare(ui::Runtime& r, Object* source, Object* copy, bool reference, int& widgets, int& faces, int& wrong) {
    for (int32_t i = 0; i < ui::children_of(r, copy).num; ++i) {
        auto* child = ui::child_of(r, copy, i);
        auto* from = ui::child_of(r, source, i);
        if (!child || !from) continue;
        const float* now = r.edges(child);
        // RenderBounds is not saved, but a docked face leaves its pixels in Position.
        const auto& saved = ui::position_of(r, from);
        const float* then = saved.value;
        bool same = true;
        for (int face = 0; face < ui::FaceCount; ++face)
            if (saved.scale[face] == ui::Scale::PixelViewport) {
                ++faces;
                same &= std::fabs(now[face] - then[face]) <= 0.01f;
            }
        ++widgets;
        if (reference && !same) ++wrong;
        if (!reference || !same)
            std::printf("%s\t%s\t%s\t%g %g %g %g\t%g %g %g %g\n", same || !reference ? "" : "DIFFERENT",
                        apt::type_name(child).c_str(), child->path().c_str(), now[0], now[1], now[2], now[3],
                        then[0], then[1], then[2], then[3]);
        compare(r, from, child, reference, widgets, faces, wrong);
    }
}

int places(Linker& linker, float width, float height, const std::vector<std::string>& scenes) {
    Vm vm(linker);
    vm.register_core_natives();
    World world(linker, vm);
    ui::Runtime runtime(world, vm);
    std::string error;
    if (!runtime.bind_layout(&error)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return 1;
    }
    ui::add_positions(runtime);
    runtime.client = vm.new_object(linker.find_class("TdGame.TdGameUISceneClient"), nullptr, names().make("Client"));
    const bool reference = width == 1280.f && height == 720.f;
    int widgets = 0, faces = 0, wrong = 0;
    for (const auto& path : scenes) {
        auto* source = linker.find(path);
        if (!source) {
            std::fprintf(stderr, "no scene %s\n", path.c_str());
            return 1;
        }
        auto* scene = runtime.place(source, width, height);
        const int before = widgets, bad = wrong;
        compare(runtime, source, scene, reference, widgets, faces, wrong);
        std::printf("scene\t%s\t%d widgets\t%d different\n", path.c_str(), widgets - before, wrong - bad);
    }
    std::printf("all\t%d widgets\t%d faces\t%d different\n", widgets, faces, wrong);
    return wrong ? 1 : 0;
}

void describe(ui::Runtime& r, Object* o, int depth) {
    for (int32_t i = 0; i < ui::children_of(r, o).num; ++i) {
        auto* child = ui::child_of(r, o, i);
        if (!child) continue;
        std::string states;
        const auto stack = apt::property(child, "StateStack");
        for (int32_t k = 0; k < stack.array().num; ++k) states += " " + apt::type_name(stack.element(k).object()).substr(8);
        const float* edge = r.edges(child);
        std::printf("%*s%s\t%s\t%s%s\t%g %g %g %g\n", depth * 2, "", names().str(child->name).c_str(),
                    apt::type_name(child).c_str(), r.world.get_bool(child, "bHidden") ? "hidden" : "", states.c_str(),
                    edge[0], edge[1], edge[2], edge[3]);
        describe(r, child, depth + 1);
    }
}

int open(Linker& linker, const ConfigDb& config, float width, float height, const std::vector<std::string>& scenes) {
    Vm vm(linker);
    vm.register_core_natives();
    World world(linker, vm);
    register_engine_actor_natives(vm, world);
    world.set_game_config(config);
    ui::Runtime runtime(world, vm);
    auto made = [&](const char* path) { return vm.new_object(linker.find_class(path), nullptr, names().make(path)); };
    auto* player = made("Engine.LocalPlayer");
    auto* controller = made("TdGame.TdPlayerController");
    world.set_object(player, "Actor", controller);
    world.set_object(controller, "Player", player);
    runtime.impl().player = player;
    runtime.resize(width, height);
    // Without a platform behind it the engine has no online part.
    vm.register_native("Engine.GameEngine.GetOnlineSubsystem", [](Vm& vm, Frame& f, Object*, uint8_t* out) {
        vm.finish(f);
        if (out) put_object(out, nullptr);
    });
    std::string error;
    if (!runtime.start(&error)) return std::fprintf(stderr, "%s\n", error.c_str()), 1;
    for (const auto& path : scenes) {
        auto* source = linker.find(path);
        Object* scene = nullptr;
        if (!source || !runtime.open(source, 0, &scene)) {
            std::fprintf(stderr, "%s did not open\n", path.c_str());
            continue;
        }
        runtime.tick(1.f / 30.f);
        std::printf("scene\t%s\n", path.c_str());
        describe(runtime, scene, 1);
        if (auto* focus = runtime.focused(scene)) std::printf("focus\t%s\n", names().str(focus->name).c_str());
    }
    for (const auto& name : vm.missing_natives()) std::printf("missing\t%s\n", name.c_str());
    for (const auto& name : runtime.impl().unwritten) std::printf("unwritten\t%s\n", name.c_str());
    for (const auto& item : world.event_errors()) std::printf("error\t%s\t%d\n", item.first.c_str(), int(item.second));
    return vm.missing_natives().empty() && world.event_errors().empty() ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
    const std::string command = argc > 3 ? argv[2] : "";
    if (command != "reach" && !((command == "places" || command == "open") && argc > 5)) {
        std::fprintf(stderr, "usage: %s <dir> reach <Package.Scene>...\n"
                             "       %s <dir> places|open <width> <height> <Package.Scene>...\n", argv[0], argv[0]);
        return 2;
    }
    Linker linker;
    auto load = [&](const char* name) {
        std::string error;
        auto package = Package::load_file(std::string(argv[1]) + "/" + name + ".upk", &error);
        if (!package) {
            std::fprintf(stderr, "%s: %s\n", name, error.c_str());
            return false;
        }
        linker.add_package(std::move(package));
        return true;
    };
    for (const char* name : kCode)
        if (!load(name)) return 1;
    for (const char* name : kInterface)
        if (!load(name)) return 1;
    linker.link();
    const auto& stats = linker.stats();
    std::fprintf(stderr, "exports %d, unresolved imports %d, scripts %d of %d\n", stats.exports,
                 stats.imports_unresolved, stats.scripts_ok, stats.scripts);
    if (command == "reach")
        return reach(linker, std::vector<std::string>(argv + 3, argv + argc));
    // <dir>/game holds the Config and Localization folders of the PC game.
    ConfigDb config;
    InstanceStats instances;
    std::string error;
    const char* language = std::getenv("ME_LANGUAGE");
    if (!load_pc_config(std::string(argv[1]) + "/game", language ? language : "FRA", &config, &error)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return 1;
    }
    if (!instantiate_all(linker, &instances, [&] { apply_config(linker, config, config); }) || instances.failures) {
        std::fprintf(stderr, "%s\n", instances.errors.empty() ? "instances" : instances.errors.front().c_str());
        return 1;
    }
    if (command == "open")
        return open(linker, config, std::strtof(argv[3], nullptr), std::strtof(argv[4], nullptr),
                    std::vector<std::string>(argv + 5, argv + argc));
    return places(linker, std::strtof(argv[3], nullptr), std::strtof(argv[4], nullptr),
                  std::vector<std::string>(argv + 5, argv + argc));
}
