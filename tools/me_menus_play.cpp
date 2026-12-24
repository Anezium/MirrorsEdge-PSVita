// Walks through the menus of the player's packages as a player does, without a picture: each step presses a button and
// says which scene is on top, what has the focus, whether the game stands still and which command came out.
#include <cstdio>
#include <functional>
#include <iostream>
#include <sstream>
#include <stdexcept>

#include "core/kismet.h"
#include "core/me_sp01.h"
#include "core/me_title.h"
#include "core/player.h"
#include "core/ui/base.h"
#include "host/ui_picture.h"
#include "vita/me_ui_gxm.h"
#include "me_settings_effects.h"

namespace {
using namespace amr;

const struct { const char* name; uint32_t bit; } kButtons[] = {
    {"cross", MeMenuPad::Cross}, {"circle", MeMenuPad::Circle}, {"square", MeMenuPad::Square}, {"triangle", MeMenuPad::Triangle},
    {"up", MeMenuPad::Up}, {"down", MeMenuPad::Down}, {"left", MeMenuPad::Left}, {"right", MeMenuPad::Right},
    {"l", MeMenuPad::L}, {"r", MeMenuPad::R}, {"start", MeMenuPad::Start}, {"select", MeMenuPad::Select}};

std::string text(World& w, Object* o, const char* name) {
    const auto value = apt::property(o, name);
    return value.data && value.property->pk == PropKind::Str ? str_get(value.array()) : "";
}

void say(MeMenus& menus, World& w, const std::string& step) {
    auto& r = menus.runtime();
    std::string line = step + "\t";
    const auto scenes = apt::property(r.client, "ActiveScenes").array();
    Object* top = nullptr;
    for (int32_t i = 0; i < scenes.num; ++i) {
        top = static_cast<Object**>(scenes.data)[i];
        line += (i ? ">" : "") + names().str(w.get_name(top, "SceneTag"));
    }
    auto* focus = top ? r.focused(top) : nullptr;
    line += "\t" + (focus ? names().str(focus->name) : std::string("-"));
    line += menus.paused() ? "\tpaused" : "\truns";
    if (auto* player = w.local_player(); player && player->controller())
        if (auto* pawn = w.get_object(player->controller(), "Pawn")) {
            const auto at = w.get_vec(pawn, "Location");
            char text[96];
            std::snprintf(text, sizeof text, "\tat %.0f %.0f %.0f health %d", double(at.x), double(at.y), double(at.z),
                          int(apt::property(pawn, "Health").as<int32_t>(PropKind::Int)));
            line += text;
        }
    std::cout << line << '\n';
}

// An event of the scripts, without parameters: event:pawn:Suicide, event:game:RestartFromLastCheckpoint.
void call(World& w, const std::string& who, const std::string& event) {
    auto* player = w.local_player();
    auto* controller = player ? player->controller() : nullptr;
    auto* object = who == "game" ? w.get_object(w.world_info(), "Game") : who == "pawn" ? w.get_object(controller, "Pawn") : controller;
    if (!object || !w.event(object, event.c_str())) std::cout << "no event\t" << who << '\t' << event << '\n';
}

// The objects of the classes with this word in their name, and what refers to them in a sequence.
void list(World& w, const std::string& word) {
    for (const auto* o : w.linker().objects()) {
        if (!o || !o->cls || o->path().find("Default__") != std::string::npos) continue;
        const auto type = names().str(o->cls->name);
        if (type.find(word) == std::string::npos) continue;
        std::cout << "object\t" << type << '\t' << o->path();
        for (const auto* property : o->cls->all_props) {
            const auto name = names().str(property->name);
            const auto value = apt::property(const_cast<Object*>(o), name.c_str());
            if (!value.data) continue;
            if (value.property->pk == PropKind::Object && value.object()) std::cout << '\t' << name << '=' << value.object()->path();
            if (value.property->pk == PropKind::Str) std::cout << "\t" << name << "=\"" << str_get(value.array()) << "\"";
            if (value.property->pk == PropKind::Name) std::cout << '\t' << name << '=' << names().str(value.as<Name>(PropKind::Name));
        }
        std::cout << '\n';
    }
}

int problems(MeRuntime& rt, World& w) {
    for (const auto& line : rt.vm->log()) std::cout << "log\t" << line << '\n';
    for (const auto& name : rt.vm->missing_natives()) std::cout << "missing\t" << name << '\n';
    for (const auto& item : w.event_errors()) std::cout << "error\t" << item.first << '\t' << item.second << '\n';
    return int(rt.vm->missing_natives().size() + w.event_errors().size());
}

const char* go_name(MeMenuOrder::Go go) {
    static const char* const text[] = {"none", "play", "main menu", "quit", "unknown"};
    return text[int(go)];
}
}  // namespace

// What the open scenes hold in video memory on the console, with the pack ME_PICTURES of me_cook_menus.
void memory(MeMenus& menus) {
    const char* pack = std::getenv("ME_PICTURES");
    const char* language = std::getenv("ME_LANGUAGE");
    ui::DrawList list;
    menus.runtime().draw(list);
    vita::MeUiGxm gxm;
    if (language) gxm.set_language(language);
    if (!pack || !gxm.init(pack)) return void(std::cout << "memory\tno pack " << gxm.error() << '\n');
    gxm.stage(list, {});
    gxm.flush();
    size_t letters = 0, pages = 0, all = 0, missing = 0;
    for (const auto& p : gxm.loaded()) {
        if (p.source < 0) {
            ++missing;
            continue;
        }
        const auto bytes = gxm.pack()[size_t(p.source)].bytes;
        all += bytes;
        if (std::string(gxm.pack().name(size_t(p.source))).find("UI_Fonts_Final.") != std::string::npos) letters += bytes, ++pages;
    }
    std::cout << "memory\tletters " << letters << " in " << pages << " pages\tall " << all << "\theld " << gxm.counts().video_bytes
              << "\twithout picture " << missing << '\n';
}

// The scenes that are open, over a grey ground. ME_GAME is the folder of the PC game, for the textures.
void picture(MeMenus& menus, const std::string& file) {
    auto& r = menus.runtime();
    ui::DrawList list;
    r.draw(list);
    const char* game = std::getenv("ME_GAME");
    if (std::getenv("ME_QUADS"))
        for (const auto& q : list.quads)
            std::cout << "quad\t" << (q.texture ? q.texture->path() : "") << '\t' << q.x[0] << ' ' << q.y[0] << ' ' << q.x[2] << ' ' << q.y[2]
                      << '\t' << q.color[0] << ' ' << q.color[1] << ' ' << q.color[2] << ' ' << q.color[3] << '\t' << q.column << '\n';
    std::cout << "picture\t" << file << '\t' << list.quads.size() << " quads\n";
    if (!write_ui_picture(list, ui::menu_fade(r), 1280, 720, game ? game : "", file, &r.world.linker())) std::cout << "no picture\n";
}

// Steps: a button, a number of frames to wait, memory, picture:<file.ppm>, list:<word of a class name>, event:<game, pawn,
// player>:<name>, to:<widget>, which goes down until that one has the focus, playable, which goes to where the pad rules,
// effects, which reads what the options have done to a chapter, or save, which reads where profile.sav goes on.
int main(int argc, char** argv) try {
    if (argc < 5) {
        std::cerr << "usage: me_menus_play title <data> <save> <folder:folder...> [step...]\n"
                     "       me_menus_play story <data> <save> <stage> <folder:folder...> <options> [step...]\n"
                     "       me_menus_play training <data> <save> <collision> <folder:folder...> <options> [step...]\n";
        return 2;
    }
    std::cout << std::unitbuf;
    const std::string mode = argv[1], data = argv[2], save = argv[3];
    std::string error;
    MeProfile profile = default_me_profile();
    load_me_profile(save, profile, error);
    // ME_SAVE=<chapter>:<checkpoint>: a game that was left there.
    if (const char* given = std::getenv("ME_SAVE")) {
        const std::string place = given;
        const auto at = place.find(':');
        if (at == std::string::npos || !me_chapter_for_id(place.substr(0, at), profile.current_chapter)) throw std::runtime_error("ME_SAVE");
        profile.last_checkpoint_name = place.substr(at + 1);
    }
    MeMenuPad pad;
    std::function<void()> effects, playable;
    const auto goes_on = [&] {
        MeProfile file = default_me_profile();
        load_me_profile(save, file, error);
        std::cout << "save\t" << me_chapter_id(file.current_chapter) << '\t' << file.last_checkpoint_name << '\n';
    };
    const auto play = [&](MeMenus& menus, World& w, int first, const std::function<MeMenuOrder()>& frame) {
        menus.runtime().resize(1280.f, 720.f);
        say(menus, w, "start");
        for (int i = first; i < argc; ++i) {
            const std::string step = argv[i];
            if (step == "memory") {
                memory(menus);
                continue;
            }
            if (step.rfind("picture:", 0) == 0) {
                picture(menus, step.substr(8));
                continue;
            }
            if (step.rfind("list:", 0) == 0) {
                list(w, step.substr(5));
                continue;
            }
            if (step == "save") {
                goes_on();
                continue;
            }
            if (step == "effects" && effects) {
                effects();
                continue;
            }
            if (step == "playable" && playable) {
                playable();
                say(menus, w, step);
                continue;
            }
            if (step.rfind("to:", 0) == 0) {
                const auto there = [&] {
                    const auto scenes = apt::property(menus.runtime().client, "ActiveScenes").array();
                    auto* top = scenes.num ? static_cast<Object**>(scenes.data)[scenes.num - 1] : nullptr;
                    auto* focus = top ? menus.runtime().focused(top) : nullptr;
                    return focus && names().str(focus->name) == step.substr(3);
                };
                for (int tries = 0; tries < 20 && !there(); ++tries) {
                    pad.buttons = MeMenuPad::Down;
                    frame();
                    pad.buttons = 0;
                    frame(), frame();
                }
                say(menus, w, step);
                if (!there()) throw std::runtime_error("no focus on " + step.substr(3));
                continue;
            }
            if (step.rfind("event:", 0) == 0) {
                const auto at = step.find(':', 6);
                call(w, step.substr(6, at - 6), step.substr(at + 1));
                say(menus, w, step);
                continue;
            }
            if (step.rfind("op:", 0) == 0) {  // op:SeqAct_TdTutorialCompleted: the first operation of this class gets its impulse
                for (auto* op : w.linker().objects())
                    if (op && op->cls && names().str(op->cls->name) == step.substr(3) && op->path().find("Default__") == std::string::npos) {
                        std::cout << "op\t" << op->path() << '\n';
                        w.kismet()->activate_input(op, 0);
                        break;
                    }
                continue;
            }
            int frames = std::atoi(step.c_str());
            MeMenuOrder order;
            for (const auto& button : kButtons)
                if (step == button.name) {
                    pad.buttons = button.bit;
                    order = frame();
                    pad.buttons = 0;
                    frames = 2;
                }
            while (frames-- > 0 && !order) order = frame();
            say(menus, w, step);
            if (order) {
                goes_on();
                std::cout << "order\t" << go_name(order.go) << '\t' << me_chapter_id(order.chapter) << '\t'
                          << order.checkpoint << '\t' << order.options << '\n';
                break;
            }
        }
    };
    const auto cut = [](const std::string& list) {
        std::vector<std::string> out;
        std::istringstream in(list);
        for (std::string one; std::getline(in, one, ':');) out.push_back(one);
        return out;
    };
    const char* asked = std::getenv("ME_LANGUAGE");
    const std::string language = asked ? asked : "FRA";
    if (mode == "title") {
        MeTitle title(data, cut(argv[4]), language);
        title.start(&profile, save);
        for (const auto& step : title.steps()) std::cout << "startup\t" << step << '\n';
        play(title.menus(), title.world(), 5, [&] { return title.frame(pad); });
        return problems(title.runtime(), title.world()) ? 1 : 0;
    }
    if (argc < 7) throw std::runtime_error("story: too few words");
    if (mode == "training") {  // <stage> holds the collision of the seven levels
        me_real_menus = true;
        me_menu_folders = cut(argv[5]);
        MeRuntime rt;
        if (!rt.boot(data, language, [](const std::string& line) { std::cerr << line << '\n'; }, MeRuntime::Use::PrepareWorld)) return 1;
        MeWorld session(rt);
        if (!session.prepare(argv[4], error)) throw std::runtime_error(error);
        session.enable_menus(&profile, save, argv[6]);
        const auto game = session.start();
        if (!game.error.empty()) throw std::runtime_error(game.error);
        play(*session.menus(), session.world, 7, [&] {
            auto& menus = *session.menus();
            menus.keys(pad);
            PadSample sample;
            sample.dt = pad.dt;
            if (!menus.paused()) session.tick_pad(sample);
            menus.step(pad.dt);
            return menus.take_order();
        });
        return problems(rt, session.world) ? 1 : 0;
    }
    const std::string stage = argv[4];
    me_real_menus = !std::getenv("ME_NO_MENUS");  // the same level without them, to compare
    const auto levels = sp01::read_levels(stage + "/zone0.levels");
    MeRuntime rt;
    me_menu_folders = cut(argv[5]);
    sp01::boot(rt, data, stage + "/plain", levels, language);
    sp01::Session session(rt);
    session.prepare(levels, stage);
    if (std::getenv("ME_NO_MENUS")) return session.start().error.empty() ? 0 : 1;
    session.enable_menus(&profile, save, argv[6]);
    const auto game = session.start();
    if (!game.error.empty()) throw std::runtime_error(game.error);
    auto& w = session.scene.world;
    playable = [&] {
        if (!session.advance_to_playable_start(error)) throw std::runtime_error("no playable start: " + error);
    };
    effects = [&] { print_settings_effects(session, profile, std::cout); };
    play(*session.menus(), w, 7, [&] {
        auto& menus = *session.menus();
        menus.keys(pad);
        PadSample sample;
        sample.dt = pad.dt;
        if (!menus.paused()) session.tick(sample);
        menus.step(pad.dt);
        return menus.take_order();
    });
    return problems(rt, w) ? 1 : 0;
} catch (const VmError& error) {
    std::cerr << "VM: " << error.message << '\n';
    return 1;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
