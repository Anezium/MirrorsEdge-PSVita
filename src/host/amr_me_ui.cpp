// Host inspection of the interface scenes of the player's own packages.
//   amr_me_ui <dir> reach <Package.Scene>...
// lists the classes of the objects of these scenes, every script function that
// can run in them, and every native function that these scripts can call.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "core/linker.h"
#include "core/script.h"

using namespace amr;

namespace {

const char* const kCode[] = {"Core", "Engine", "GameFramework", "IpDrv", "Ts", "Tp", "Fp", "TdGame"};
const char* const kInterface[] = {"UI_Fonts_Final", "UI_Skins", "TdUIResources", "TdUI", "TdUI_FrontEnd",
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

}  // namespace

int main(int argc, char** argv) {
    if (argc < 4 || std::strcmp(argv[2], "reach")) {
        std::fprintf(stderr, "usage: %s <dir> reach <Package.Scene>...\n", argv[0]);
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
    return reach(linker, std::vector<std::string>(argv + 3, argv + argc));
}
