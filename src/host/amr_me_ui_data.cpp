// What the data layer of the interface answers on the player's own files, for the comparison with the PC.
//   amr_me_ui_data texts <game folder> <language>    every localised text: file, section, key, text
//   amr_me_ui_data menus <packages> <game folder> <language>    every value that a widget of the scenes is bound to
#include <cstdio>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "core/config.h"
#include "core/instance.h"
#include "core/linker.h"
#include "core/ui/data.h"
#include "core/vm.h"
#include "core/world.h"

using namespace amr;

namespace {

std::string quoted(const std::string& text) {
    std::string out = "\"";
    for (const char c : text) {
        if (c == '"' || c == '\\') out += '\\';
        if (uint8_t(c) < 32) {
            char code[8];
            std::snprintf(code, sizeof code, "\\u%04x", c);
            out += code;
        } else {
            out += c;
        }
    }
    return out + '"';
}

int texts(const std::string& game, const std::string& language) {
    ConfigDb db;
    std::string error;
    if (!load_pc_config(game, language, &db, &error)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return 1;
    }
    for (const auto& file : db.files) {
        if (file.name.size() > 4 && NameTable::lower(file.name.substr(file.name.size() - 4)) == ".ini") continue;
        for (const auto& section : file.sections) {
            std::set<std::string> seen;
            for (const auto& key : section.keys)
                if (seen.insert(NameTable::lower(key.key)).second)
                    std::printf("[%s,%s,%s,%s]\n", quoted(file.stem).c_str(), quoted(section.name).c_str(),
                                quoted(key.key).c_str(),
                                quoted(localize(db, section.name, key.key, file.stem)).c_str());
        }
    }
    return 0;
}

const char* const kPackages[] = {"Core", "Engine", "GameFramework", "IpDrv", "Ts", "Tp", "Fp", "TdGame",
                                 "UI_Fonts_Final", "UI_Skins", "TdUIResources", "TdUI", "TdUI_FrontEnd",
                                 "TdUI_InGame", "TdUI_InGame_Tutorial", "TdUI_Options"};

// The markups of every UIDataStoreBinding inside a value.
void bindings(const Property* p, const uint8_t* data, const std::function<void(const std::string&)>& found) {
    if (p->pk == PropKind::Struct) {
        const auto* type = prop_struct_type(p);
        if (!type) return;
        const bool one = names().str(type->name) == "UIDataStoreBinding";
        for (const auto* member : type->all_props) {
            if (one && names().str(member->name) == "MarkupString") {
                const auto text = str_get(*reinterpret_cast<const ScriptArray*>(data + member->offset));
                if (!text.empty()) found(text);
            } else if (!one) {
                bindings(member, data + member->offset, found);
            }
        }
    } else if (p->pk == PropKind::Array && prop_inner(p) && prop_inner(p)->pk == PropKind::Struct) {
        const auto list = *reinterpret_cast<const ScriptArray*>(data);
        for (int32_t i = 0; i < list.num; ++i)
            bindings(prop_inner(p), static_cast<const uint8_t*>(list.data) + size_t(i) * prop_element_stride(prop_inner(p)), found);
    }
}

int menus(const std::string& folder, const std::string& game, const std::string& language) {
    Linker linker;
    std::string error;
    for (const char* name : kPackages) {
        auto package = Package::load_file(folder + "/" + name + ".upk", &error);
        if (!package) return std::fprintf(stderr, "%s: %s\n", name, error.c_str()), 1;
        linker.add_package(std::move(package));
    }
    linker.link();
    ConfigDb config;
    InstanceStats instances;
    if (!load_pc_config(game, language, &config, &error)) return std::fprintf(stderr, "%s\n", error.c_str()), 1;
    if (!instantiate_all(linker, &instances, [&] { apply_config(linker, config, config); }))
        return std::fprintf(stderr, "instances: %d failures\n", int(instances.failures)), 1;
    std::map<std::string, std::string> all;  // markup -> a widget that names it
    for (const Object* object : linker.objects()) {
        if (!object || !object->cls || !object->props || !apt::is_a(object, "UIScreenObject")) continue;
        const std::string path = object->path();
        if (path.find("Default__") != std::string::npos) continue;
        for (const auto* p : object->cls->all_props)
            bindings(p, object->props + p->offset, [&](const std::string& text) { all.emplace(text, path); });
    }

    Vm vm(linker);
    vm.register_core_natives();
    World world(linker, vm);
    world.set_game_config(config);
    ui::Runtime runtime(world, vm);
    ui::add_data(runtime);
    Object* player = ui::make(runtime, "Engine.LocalPlayer", nullptr);
    if (!ui::start_data(runtime, player, &error)) return std::fprintf(stderr, "%s\n", error.c_str()), 1;
    for (const auto& line : vm.log()) std::fprintf(stderr, "%s\n", line.c_str());

    for (const char* tag : {"OnlinePlayerData", "TdGameData"}) {
        auto* store = ui::find_store(runtime.stores, tag);
        std::vector<ui::Field> fields;
        if (store) ui::provider(store).fields(runtime, store, fields);
        std::fprintf(stderr, "%s: %zu fields\n", tag, fields.size());
        for (const auto& field : fields)
            std::fprintf(stderr, "  %s %d, %zu providers\n", field.name.c_str(), int(field.type), field.providers.size());
    }
    for (const auto& [markup, widget] : all) {
        ui::FieldValue value;
        std::string field;
        const bool one = markup.front() == '<' && markup.find('>') == markup.size() - 1;
        auto* store = one ? runtime.store(markup, nullptr, &field) : nullptr;
        const bool good = store && runtime.read(markup, nullptr, value);
        std::printf("{\"markup\":%s,\"widget\":%s,\"store\":%d,\"read\":%d,\"type\":%d,\"text\":%s,"
                    "\"range\":[%g,%g,%g,%g,%d],\"list\":[", quoted(markup).c_str(), quoted(widget).c_str(), store != nullptr,
                    good, int(value.type), quoted(value.text).c_str(), double(value.current), double(value.minimum),
                    double(value.maximum), double(value.nudge), value.whole_numbers);
        std::vector<int32_t> rows;
        std::vector<Name> tags;
        Object* list = store ? ui::provider(store).resolve_list(runtime, store, field) : nullptr;
        if (list) {
            ui::provider(list).rows(runtime, list, field, rows);
            ui::provider(list).tags(runtime, list, field, tags);
        }
        for (size_t i = 0; i < rows.size(); ++i) {
            std::printf("%s{\"row\":%d", i ? "," : "", rows[i]);
            for (const Name tag : tags) {
                ui::FieldValue cell;
                if (ui::provider(list).cell(runtime, list, field, rows[i], tag, cell) && !cell.text.empty())
                    std::printf(",%s:%s", quoted(names().str(tag)).c_str(), quoted(cell.text).c_str());
            }
            std::printf("}");
        }
        std::printf("]}\n");
    }
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    const std::string command = argc > 1 ? argv[1] : "";
    if (command == "texts" && argc == 4) return texts(argv[2], argv[3]);
    if (command == "menus" && argc == 5) return menus(argv[2], argv[3], argv[4]);
    std::fprintf(stderr, "usage: amr_me_ui_data texts <game folder> <language>\n"
                         "       amr_me_ui_data menus <packages> <game folder> <language>\n");
    return 2;
}
