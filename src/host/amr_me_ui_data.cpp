// What the data layer of the interface answers on the player's own files, for the comparison with the PC.
//   amr_me_ui_data texts <game folder> <language>    every localised text: file, section, key, text
//   amr_me_ui_data styles <packages> <game folder> <language>    the value of every style, for each state
//   amr_me_ui_data menus <packages> <game folder> <language>    every value that a widget of the scenes is bound to
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "core/config.h"
#include "core/instance.h"
#include "core/linker.h"
#include "core/me_save.h"
#include "core/me_world.h"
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

// Every style that a widget of the scenes names, for each state that the tables of the styles know.
void styles(ui::Runtime& rt) {
    auto numbers = [](const float* v, int n) {
        std::string out;
        char text[32];
        for (int i = 0; i < n; ++i) std::snprintf(text, sizeof text, i ? ",%.9g" : "%.9g", double(v[i])), out += text;
        return "[" + out + "]";
    };
    std::vector<Object*> states;
    std::vector<std::pair<const Object*, std::string>> widgets;
    for (Object* o : rt.world.linker().objects()) {
        if (!o || !o->cls || !o->props) continue;
        if (o->name.index && (o->flags & RF_ClassDefaultObject) && apt::is_a(o, "UIState")) states.push_back(o);
        if (apt::is_a(o, "UIObject") && !(o->flags & RF_ClassDefaultObject)) widgets.emplace_back(o, "");
    }
    const auto* kind = rt.world.linker().find("Engine.UIRoot.UIStyleReference");
    std::function<void(const Property*, const uint8_t*, const std::string&, const Object*)> visit =
        [&](const Property* p, const uint8_t* at, const std::string& name, const Object* widget) {
            if (p->pk == PropKind::Struct) {
                const auto* type = prop_struct_type(p);
                if (type == kind) {
                    for (Object* state : states) {
                        ui::StyleValue v;
                        if (!ui::style_in_state(rt, at, state, v)) continue;
                        const float fit[4] = {float(v.image_adjust[0]), float(v.image_adjust[1]), float(v.image_align[0]), float(v.image_align[1])};
                        std::printf("{\"widget\":%s,\"style\":%s,\"state\":%s,\"text\":%s,\"image\":%s,\"font\":%s,\"picture\":%s,"
                                    "\"uv\":%s,\"attributes\":%u,\"align\":[%d,%d,%d,%d],\"scale\":%s,\"spacing\":%s,\"fit\":[%d,%.9g],"
                                    "\"padding\":[%s,%s],\"adjust\":%s}\n",
                                    quoted(widget->path()).c_str(), quoted(name).c_str(), quoted(state->cls->path()).c_str(),
                                    numbers(v.text_color, 4).c_str(), numbers(v.image_color, 4).c_str(),
                                    quoted(v.font ? v.font->path() : "").c_str(), quoted(v.image ? v.image->path() : "").c_str(),
                                    numbers(v.coordinates, 4).c_str(), v.attributes, v.align[0], v.align[1], v.clip, v.clip_align,
                                    numbers(v.text_scale, 2).c_str(), numbers(v.text_spacing, 2).c_str(), v.auto_scale,
                                    double(v.auto_scale_minimum), numbers(v.text_padding, 2).c_str(),
                                    numbers(v.image_padding, 2).c_str(), numbers(fit, 4).c_str());
                    }
                    return;
                }
                if (type) for (const auto* inner : type->all_props) visit(inner, at + inner->offset, name + "." + names().str(inner->name), widget);
            }
        };
    for (const auto& [widget, unused] : widgets) {
        for (const auto* p : widget->cls->all_props) {
            visit(p, widget->props + p->offset, names().str(p->name), widget);
            const apt::Value value{p, widget->props + p->offset};
            const auto* part = value.object();
            if (!part || !part->props || !part->cls || !apt::is_a(part, "UIComponent")) continue;
            for (const auto* q : part->cls->all_props) visit(q, part->props + q->offset, names().str(p->name) + "/" + names().str(q->name), widget);
        }
    }
}

int menus(const std::string& folder, const std::string& game, const std::string& language,
          const std::string& save, bool only_styles) {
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
    // The places that the scripts walk through: the client of the scenes up to the engine, and its one player.
    MeNativeState state;
    vm.me_state = &state;
    vm.register_native("Engine.UIRoot.GetSceneClient", [](Vm& vm, Frame& f, Object*, uint8_t* result) {
        vm.finish(f);
        if (result) std::memcpy(result, &vm.me_state->scene_client, sizeof(Object*));
    });
    vm.register_native("Engine.UIInteraction.GetPlayerControllerId", [](Vm& vm, Frame& f, Object*, uint8_t* result) {
        vm.get_int(f);
        vm.finish(f);
        const int32_t pad = 0;
        if (result) std::memcpy(result, &pad, sizeof pad);
    });
    Object* engine = world.game_engine();
    Object* viewport = ui::make(runtime, "Engine.GameViewportClient", engine);
    runtime.interaction = ui::make(runtime, "Engine.UIInteraction", viewport);
    state.scene_client = ui::make(runtime, "TdGame.TdGameUISceneClient", runtime.interaction);
    Object* player = ui::make(runtime, "Engine.LocalPlayer", engine);
    Object* controller = ui::make(runtime, "TdGame.TdPlayerController", nullptr);
    world.set_object(player, "Actor", controller);
    const Property* players = nullptr;
    auto* held = reinterpret_cast<ScriptArray*>(ui::slot(engine, "GamePlayers", &players));
    array_resize(*held, 1, sizeof player);
    std::memcpy(held->data, &player, sizeof player);
    MeProfile profile = default_me_profile();
    ui::set_save(runtime, &profile, save);
    if (!ui::start_data(runtime, player, &error)) return std::fprintf(stderr, "%s\n", error.c_str()), 1;
    if (auto* store = ui::find_store(runtime.stores, "OnlinePlayerData")) world.set_object(controller, "OnlinePlayerData", store);
    for (const auto& line : vm.log()) std::fprintf(stderr, "%s\n", line.c_str());

    if (only_styles) {
        runtime.skin = linker.find("UI_Skins.UI_Skins_TDUISkins2");
        styles(runtime);
        return 0;
    }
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
    if ((command == "menus" || command == "styles") && (argc == 5 || argc == 6))
        return menus(argv[2], argv[3], argv[4], argc == 6 ? argv[5] : "", command == "styles");
    std::fprintf(stderr, "usage: amr_me_ui_data texts <game folder> <language>\n"
                         "       amr_me_ui_data menus <packages> <game folder> <language> [save folder]\n");
    return 2;
}
