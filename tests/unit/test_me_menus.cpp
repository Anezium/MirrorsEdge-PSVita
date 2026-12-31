#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string_view>

#include "core/instance.h"
#include "core/package.h"
#include "core/ui/base.h"
#include "core/ui/data.h"
#include "core/ui/widget_objects.h"
#include "core/me_hud.h"
#include "core/me_menus.h"
#include "core/me_title.h"
#include "temp_dir.h"
#include "test.h"

using namespace amr;
using Go = MeMenuOrder::Go;

// The four commands that the scripts of the PC game build (UIDataStore_TdGameData.StartGame, the way back to the menu
// and the end of the game).
TEST(me_menu_order_reads_the_commands_of_the_scripts) {
    const auto play = me_menu_order("start Edge_p?LoadCheckpoint=Edge_Start?AllowCPSaving=TRUE?AllowLevelAchievements=TRUE");
    CHECK(play.go == Go::Play && play.chapter == MeChapter::SP01);
    CHECK(play.checkpoint == "Edge_Start" && !play.opening_film);
    CHECK(play.options == "?LoadCheckpoint=Edge_Start?AllowCPSaving=TRUE?AllowLevelAchievements=TRUE");
    const auto tutorial = me_menu_order("start tutorial_p?AllowCPSaving=TRUE?PlayCutSceneMovie");
    CHECK(tutorial.go == Go::Play && tutorial.chapter == MeChapter::SP00 && tutorial.opening_film);
    CHECK(tutorial.checkpoint.empty());
    CHECK(me_menu_order("start TdMainMenu?Game=TdGame.TdMenuGameInfo").go == Go::MainMenu);
    CHECK(me_menu_order("disconnect").go == Go::MainMenu);
    CHECK(me_menu_order("quit").go == Go::Quit);
}

TEST(me_menu_order_refuses_what_it_does_not_know) {
    CHECK(!me_menu_order(""));
    CHECK(me_menu_order("start").go == Go::Unknown);
    const auto absent = me_menu_order("start No_Such_Map?LoadCheckpoint=x");
    CHECK(absent.go == Go::Absent && absent.map == "no_such_map");
    CHECK(me_menu_order("say hello").go == Go::Unknown);
}

TEST(me_menu_packages_continue_uses_the_card_even_without_startup_folders) {
    namespace fs = std::filesystem;
    amrtest::TempDir root("me-menu-XXXXXX");
    const auto put = [&](const std::string& dir, const std::string& name) {
        fs::create_directories(root.path + "/" + dir);
        // Empty little-endian v536 package with no imports or exports.
        const uint32_t header[23] = {kPackageTag, 536 | (43 << 16), 92};
        std::ofstream(root.path + "/" + dir + "/" + name + ".upk", std::ios::binary)
            .write(reinterpret_cast<const char*>(header), sizeof header);
    };
    for (const auto& name : me_menu_packages(false))
        if (name != kMeMenuSounds) put(name == "TdUIResources" ? "menus" : "plain", name);
    put("plain", "TdUIResources");
    put("menus/FRA", "UI_Fonts_Final");
    struct Folders {
        std::vector<std::string> saved = me_menu_folders;
        ~Folders() { me_menu_folders = saved; }
    } restore;
    me_menu_folders.clear();
    const auto check = [&] {
        Linker linker;
        try {
            add_me_menu_packages(linker, root.path, "FRA");
            add_me_menu_packages(linker, root.path, "FRA");
        } catch (const std::exception& e) {
            std::printf("    %s\n", e.what());
            CHECK(false);
            return;
        }
        CHECK(linker.packages().size() == me_menu_packages(false).size() - 1);
        for (const auto& p : linker.packages()) {
            const auto dir = p->name() == "TdUIResources" ? "/menus/" :
                             p->name() == "UI_Fonts_Final" ? "/menus/FRA/" : "/plain/";
            CHECK(p->source_path() == root.path + dir + p->name() + ".upk");
        }
    };
    CHECK((me_menu_paths(root.path, "FRA") == std::vector<std::string>{
        root.path + "/menus/FRA", root.path + "/menus", root.path + "/plain"}));
    check();
    me_menu_folders = {root.path + "/menus/FRA"};
    fs::remove(root.path + "/plain/TdUIResources.upk");
    check();

    // A bad shared package must not be reported just as a missing file in plain.
    std::ofstream(root.path + "/menus/TdUIResources.upk", std::ios::binary) << "bad tag";
    Linker incomplete;
    try {
        add_me_menu_packages(incomplete, root.path, "FRA");
        CHECK(false);
    } catch (const std::runtime_error& e) {
        const std::string message = e.what();
        CHECK(message.find("bad package tag") != std::string::npos);
        CHECK(message.find("/plain/TdUIResources.upk") != std::string::npos);
    }
}

TEST(me_credits_components_follow_their_buttons) {
    const char* data = std::getenv("ME_CAMPAIGN_DATA_ROOT");
    const char* menus = std::getenv("ME_MENUS_PACKAGES");
    if (!data || !menus) {
        amrtest::skip("ME_CAMPAIGN_DATA_ROOT or ME_MENUS_PACKAGES unset");
        return;
    }
    Linker lk;
    const auto load = [&](const std::string& path) {
        std::string error;
        auto pkg = Package::load_file(path, Package::Mode::kStream, &error);
        if (!pkg) throw std::runtime_error(path + ": " + error);
        lk.add_package(std::move(pkg));
    };
    for (const auto* name : {"Core", "Engine", "GameFramework", "Ts", "Tp", "TdGame"})
        load(std::string(data) + "/plain/" + name + ".upk");
    load(std::string(menus) + "/TdUI.upk");
    lk.link();
    InstanceStats instances;
    instantiate_all(lk, &instances);
    Vm vm(lk);
    World world(lk, vm);
    ui::Runtime runtime(world, vm);
    auto* scene = lk.find("TdUI.TdCredits");
    CHECK(scene && scene->props);
    if (!scene || !scene->props) return;
    ui::copy_scene(runtime, scene);
    std::vector<const Object*> buttons, owners;
    vm.visit_created([&](const Object& o) {
        const auto name = names().str(o.name);
        if (name.find("ButtonTemplate") == 0) buttons.push_back(&o);
        if (name == "ButtonBarStringRendererDS") owners.push_back(o.outer);
    });
    CHECK_EQ(buttons.size(), 6u);
    CHECK(owners == buttons);
}

namespace {
struct RetailTitle {
    amrtest::TempDir dir{"me-retail-XXXXXX"};
    MeProfile profile = default_me_profile();
    MeVitaSettings panel;
    MeVitaSettings* previous = me_vita_settings;
    MeTitle title;
    ui::Runtime& ui;

    RetailTitle(const std::string& data, const std::string& menus, uint32_t installed)
        : title(data, {data + "/plain", menus}, "INT"), ui(start(installed)) {}
    ui::Runtime& start(uint32_t installed) {
        profile.language = MeHudLanguage::INT;
        panel.bind(&profile, dir.path, {MeHudLanguage::INT, MeHudLanguage::FRA});
        panel.installed = installed;
        me_vita_settings = &panel;
        title.start(&profile, dir.path);
        title.menus().runtime().resize(1280, 720);
        return title.menus().runtime();
    }
    ~RetailTitle() {
        me_read_fault = nullptr;
        me_vita_settings = previous;
        CHECK(ui.vm.missing_natives().empty() && title.world().event_errors().empty());
        CHECK(finish_me_profile_saves(kMeSaveLimitMs));
    }
    void press(uint32_t button, int frames = 60) {
        title.frame({button});
        for (int i = 1; i < frames; ++i) title.frame({});
    }
    Object* scene() {
        const auto list = apt::property(ui.client, "ActiveScenes").array();
        return list.num ? static_cast<Object**>(list.data)[list.num - 1] : nullptr;
    }
    bool focus(const char* name) {
        auto* button = scene() ? ui.focused(scene()) : nullptr;
        return button && names().str(button->name) == name;
    }
    void main_menu() {
        press(0, 120);
        press(MeMenuPad::Cross, 120);
        press(MeMenuPad::Cross, 90);
        CHECK(scene() && names().str(scene()->name) == "TdMainMenu");
        if (focus("LoadLevelButton")) press(MeMenuPad::Down, 5);
        CHECK(focus("NewGameButton"));
    }
    std::vector<int32_t> rows(const char* store, const char* field) {
        auto* source = title.menus().store(store);
        std::vector<int32_t> result;
        CHECK(source && ui.store_ops(source).rows(ui, source, field, result));
        return result;
    }
};
}

TEST(me_native_vita_options) {
    const char* data = std::getenv("ME_CAMPAIGN_DATA_ROOT");
    const char* menus = std::getenv("ME_MENUS_PACKAGES");
    if (!data || !menus) return amrtest::skip("ME_CAMPAIGN_DATA_ROOT or ME_MENUS_PACKAGES unset");
    RetailTitle menu(data, menus, 0x7ff);
    menu.ui.resize(960, 544);
    menu.main_menu();
    using P = MeMenuPad;
    auto& rt = menu.ui;
    const auto child = [&](const char* name) { return ui::find_child(rt, menu.scene(), names().make(name), true); };
    const auto markup = [&](const char* name) {
        const auto text = apt::property(child(name), "DataSource").field("MarkupString");
        return text.data ? str_get(text.as<ScriptArray>(PropKind::Str)) : std::string();
    };
    CHECK(child("LoadLevelButton") && ui::enabled(rt, child("LoadLevelButton"), 0, true));
    menu.press(P::Left);
    menu.press(P::Left);
    CHECK(menu.focus("GamepadButton"));
    menu.press(P::Up);
    CHECK(menu.focus("VitaSettingsButton"));
    if (!menu.focus("VitaSettingsButton")) return;
    menu.press(P::Down);
    CHECK(menu.focus("GamepadButton"));
    menu.press(P::Up);
    menu.press(P::Cross);
    CHECK(menu.title.menus().blocks_gameplay_input());
    CHECK(apt::is_a(menu.scene(), "TdUIScene_OptionMenu"));
    CHECK(markup("TitleLabel") == "PS VITA");
    CHECK(menu.focus("DifficultyLabel"));
    CHECK(markup("DescriptionLabel").find("30 FPS") != std::string::npos);
    CHECK(markup("DifficultyLabel") == "FRAME RATE");
    CHECK(markup("SubtitlesLabel") == "GRIP L2/R2");
    CHECK(markup("UnitLabel") == "LANGUAGE");
    CHECK(markup("ReticuleLabel") == "CHECK FOR UPDATES");
    menu.press(P::Up);
    CHECK(menu.focus("ReticuleLabel"));
    menu.press(P::Down);
    CHECK(menu.focus("DifficultyLabel"));
    menu.press(P::Right);
    menu.press(P::Down);
    CHECK(markup("DescriptionLabel").find("rear touch") != std::string::npos);
    menu.press(P::Left);
    menu.press(P::Down);
    CHECK(menu.focus("UnitLabel"));
    menu.press(P::Right);
    menu.press(P::Down);
    menu.press(P::Right);
    CHECK(!menu.profile.grip_rear_touch && menu.profile.perf_mode == MePerfMode::Quality30);
    menu.press(P::Circle);
    CHECK(menu.focus("VitaSettingsButton"));
    CHECK(menu.profile.language == MeHudLanguage::INT && menu.profile.check_updates);
    CHECK(!menu.profile.grip_rear_touch && menu.profile.perf_mode == MePerfMode::Quality30);
    menu.press(P::Cross);
    for (auto k : {P::Right, P::Down, P::Right, P::Down, P::Left, P::Down, P::Left}) menu.press(k, 12);
    menu.press(P::Cross);
    CHECK(menu.focus("VitaSettingsButton"));
    CHECK(menu.profile.grip_rear_touch && menu.profile.perf_mode == MePerfMode::Performance60);
    CHECK(menu.profile.language == MeHudLanguage::FRA && !menu.profile.check_updates);
    CHECK(load_me_language(menu.dir.path) == "FRA" && !load_me_updates(menu.dir.path));
    MeProfile saved;
    std::string error;
    CHECK(boot_me_saves(menu.dir.path, saved, error) == MeFileState::Good);
    CHECK(saved.grip_rear_touch && saved.perf_mode == MePerfMode::Performance60 && !saved.check_updates);
    CHECK(std::filesystem::exists(me_profile_path(menu.dir.path)) &&
          std::filesystem::file_size(me_profile_path(menu.dir.path)) == 144);
}

TEST(me_grip_retail_buttons) {
    const char* data = std::getenv("ME_CAMPAIGN_DATA_ROOT");
    const char* menus = std::getenv("ME_MENUS_PACKAGES");
    if (!data || !menus) return amrtest::skip("ME_CAMPAIGN_DATA_ROOT or ME_MENUS_PACKAGES unset");
    RetailTitle menu(data, menus, 0);
    menu.main_menu();
    auto& rt = menu.ui;
    const auto icon = [&](const char* key) {
        const auto text = rt.localize("TdButtonFont", key, "TdGameUI");
        CHECK(!text.empty());
        return text;
    };
    CHECK(ui::button_text(rt, {}, "GBA_LookBehind", false) == icon("PS3_B"));
    CHECK(ui::button_text(rt, {}, "GBA_LookAt", false) == "RIGHT");
    using P = MeMenuPad;
    for (bool grip : {false, true}) {
        if (grip) {
            for (auto key : {P::Up, P::Cross, P::Down, P::Right, P::Cross, P::Down}) menu.press(key, 35);
            CHECK(menu.profile.grip_rear_touch && !menu.panel.page);
        }
        auto* store = menu.title.menus().store("StringAliasBindings");
        CHECK(store);
        if (!store) return;
        const auto hint = [&](const char* command) {
            ui::FieldValue out;
            CHECK(ui::provider(store).get(rt, store, command, -1, out));
            return out.text;
        };
        CHECK(hint("GBA_LookAt") == (grip ? icon("PS3_B") : "RIGHT ARROW"));
        CHECK(hint("GBA_LookBehind") == icon(grip ? "PS3_RightBumper" : "PS3_B"));
        for (bool swapped : {false, true}) {
            const auto button = [&](const char* action) { return ui::button_text(rt, {}, action, swapped); };
            CHECK(button("GBA_Jump") == icon(swapped ? "PS3_RightBumper" : "PS3_LeftBumper"));
            CHECK(button("GBA_Crouch") == (grip ? icon(swapped ? "PS3_RightTrigger" : "PS3_LeftTrigger")
                                                : icon(swapped ? "PS3_LeftBumper" : "PS3_RightBumper")));
            CHECK(button("GBA_LookBehind") == (grip ? icon(swapped ? "PS3_LeftBumper" : "PS3_RightBumper") : icon("PS3_B")));
            CHECK(button("GBA_Fire") == (grip ? icon(swapped ? "PS3_LeftTrigger" : "PS3_RightTrigger") : icon("PS3_X")));
            CHECK(button("GBA_ReactionTime") == (grip ? icon("PS3_X") : "LEFT"));
            CHECK(button("GBA_LookAt") == (grip ? icon("PS3_B") : "RIGHT"));
            CHECK(button("GBA_ZoomWeapon") == "UP");
        }
        if (!grip) {
            menu.press(P::Left, 20);
            menu.press(P::Left, 20);
        }
        CHECK(menu.focus("GamepadButton"));
        menu.press(P::Cross);
        const auto keys = apt::property(menu.scene(), "KeyData");
        CHECK(keys.data);
        if (!keys.data) return;
        auto check_label = [&](const char* key, const char* command, bool swapped) {
            auto* label = ui::find_child(rt, menu.scene(), names().make(std::string("ControllerLabel_") + key), true);
            CHECK(label);
            if (!label) return;
            std::string action;
            for (int i = 0; i < keys.array().num; ++i) {
                auto* item = keys.element(i).object();
                if (item && ui::same_text(ui::get_text(item, "Command"), command)) action = ui::get_text(item, "FriendlyName");
            }
            CHECK(!action.empty());
            const auto expected = ui::button_text(rt, {}, command, swapped) + ": " + action;
            CHECK(ui::pad_label(rt, label, action) == expected);
            const auto markup = apt::property(label, "DataSource").field("MarkupString");
            CHECK(str_get(markup.as<ScriptArray>(PropKind::Str)) == expected);
        };
        check_label("RightShoulder", "GBA_LookBehind", false);
        check_label("LeftShoulder", "GBA_Jump", false);
        check_label("RightTrigger", "GBA_Fire", false);
        check_label("LeftTrigger", "GBA_Crouch", false);
        check_label("B", "GBA_LookAt", false);
        if (!grip) {
            menu.press(P::Circle);
            continue;
        }
        // Preview type C before applying it, then let the retail script rewrite settings.sav.
        for (int i = 0; i < 10 && !menu.focus("ControllerConfLabel"); ++i) menu.press(P::Down, 5);
        CHECK(menu.focus("ControllerConfLabel"));
        menu.press(P::Right, 5);
        menu.press(P::Right, 5);
        check_label("LeftShoulder", "GBA_LookBehind", true);
        check_label("RightShoulder", "GBA_Jump", true);
        check_label("LeftTrigger", "GBA_Fire", true);
        check_label("RightTrigger", "GBA_Crouch", true);
        menu.press(P::Cross);
        CHECK(finish_me_profile_saves(kMeSaveLimitMs));
        std::vector<uint8_t> content;
        std::string why;
        CHECK(load_me_settings(menu.dir.path, content, why) == MeSettingsFile::Good);
        CHECK(settings_grip(content) && content.size() > 18);
    }
}

TEST(me_vita_ux_retail_first_visit) {
    const char* data = std::getenv("ME_CAMPAIGN_DATA_ROOT");
    const char* menus = std::getenv("ME_MENUS_PACKAGES");
    if (!data || !menus) return amrtest::skip("ME_CAMPAIGN_DATA_ROOT or ME_MENUS_PACKAGES unset");
    using Pad = MeMenuPad;
    for (uint32_t installed : {0u, 1u << 10, 0x7ffu}) {
        RetailTitle menu(data, menus, installed);
        menu.main_menu();
        auto* button = ui::find_child(menu.ui, menu.scene(), names().make("LoadLevelButton"), true);
        CHECK(button && menu.ui.world.get_bool(button, "bHidden") == !installed);
        CHECK(button && ui::enabled(menu.ui, button, 0, true) == bool(installed));
        menu.press(Pad::Down, 5);
        CHECK(menu.focus("LoadLevelButton") == bool(installed));
        if (installed && menu.focus("LoadLevelButton")) {
            menu.press(Pad::Cross);
            CHECK(menu.scene() && names().str(menu.scene()->name) == "TdLoadLevel");
            const auto maps = menu.rows("TdGameData", "TdMaps");
            for (int i = 0; i < 11; ++i)
                if (installed & (1u << i)) CHECK(std::find(maps.begin(), maps.end(), i) != maps.end());
            CHECK(finish_me_profile_saves(kMeSaveLimitMs));
            CHECK(std::filesystem::is_empty(menu.dir.path));
            menu.press(Pad::Circle);
        }
        menu.press(Pad::Left, 20);
        CHECK(menu.focus("UnlocksButton"));
        menu.press(Pad::Cross);
        CHECK(menu.scene() && names().str(menu.scene()->name) == "TdUnlocks");
        for (const char* field : {"UnlockedArtwork", "UnlockedVideos", "UnlockedMusic"})
            CHECK(menu.rows("TdUnlocksData", field).empty());
        CHECK(finish_me_profile_saves(kMeSaveLimitMs));
        CHECK(std::filesystem::is_empty(menu.dir.path));
    }
}

TEST(me_vita_ux_retail_settings_read_error) {
    const char* data = std::getenv("ME_CAMPAIGN_DATA_ROOT");
    const char* menus = std::getenv("ME_MENUS_PACKAGES");
    if (!data || !menus) return amrtest::skip("ME_CAMPAIGN_DATA_ROOT or ME_MENUS_PACKAGES unset");
    for (bool fail : {false, true}) {
        RetailTitle menu(data, menus, 0);
        const auto path = menu.dir.path + "/settings.sav";
        const auto bytes = [&] {
            std::ifstream in(path, std::ios::binary);
            return std::vector<char>(std::istreambuf_iterator<char>(in), {});
        };
        save_me_language(menu.dir.path, "FRA");
        CHECK(finish_me_profile_saves(kMeSaveLimitMs));
        const auto before = bytes();
        CHECK(!before.empty());
        if (fail) me_read_fault = [](const char* name) {
            return std::string_view(name).find("settings.sav") != std::string_view::npos ? EIO : 0;
        };
        menu.main_menu();
        me_read_fault = nullptr;  // the card accepts writes again
        const auto& log = menu.ui.vm.log();
        CHECK(std::any_of(log.begin(), log.end(), [](const auto& line) {
            return line.find("settings.sav: ReadError") != std::string::npos;
        }) == fail);
        menu.press(MeMenuPad::Cross);
        menu.press(MeMenuPad::Cross);
        CHECK(finish_me_profile_saves(kMeSaveLimitMs));
        CHECK(std::filesystem::exists(me_profile_path(menu.dir.path)));
        CHECK((bytes() == before) == fail);
    }
}

namespace {
using MenuKey = MeMenuPad;

bool enter_options(RetailTitle& menu) {
    menu.main_menu();
    menu.press(MenuKey::Left, 30);
    menu.press(MenuKey::Left, 30);
    CHECK(menu.focus("GamepadButton"));
    menu.press(MenuKey::Up, 15);
    CHECK(menu.focus("VitaSettingsButton"));
    return menu.focus("VitaSettingsButton");
}

std::string value(RetailTitle& menu, const char* name) {
    auto* widget = ui::find_child(menu.ui, menu.scene(), names().make(name), true);
    auto* text = widget ? menu.ui.world.get_object(widget, "StringRenderComponent") : nullptr;
    return text ? ui::text_of(menu.ui, text, true) : "";
}

std::string file_contents(const std::string& path) {
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), {}};
}
}  // namespace

// Keep the Issue 7 case names so the same suite exercises the replacement UI.
TEST(me_vita_ux_localized_overlay) {
    const char* data = std::getenv("ME_CAMPAIGN_DATA_ROOT");
    const char* menus = std::getenv("ME_MENUS_PACKAGES");
    if (!data || !menus) return amrtest::skip("ME_CAMPAIGN_DATA_ROOT or ME_MENUS_PACKAGES unset");
    RetailTitle menu(data, menus, 0);
    if (!enter_options(menu)) return;
    auto& settings = menu.panel;
    settings.languages.clear();
    for (int i = 0; i < kMeLanguages; ++i) settings.languages.push_back(MeHudLanguage(i));
    for (int i = 0; i < kMeLanguages; ++i) {
        menu.profile.language = MeHudLanguage(i);
        menu.press(MenuKey::Cross);
        CHECK(settings.page && menu.scene() == settings.page);
        if (!settings.page) return;
        CHECK(value(menu, "TitleLabel") == "PS VITA");
        CHECK(value(menu, "SubtitlesLabel").find("L2/R2") != std::string::npos);
        for (const char* name : {"DifficultyLabel", "SubtitlesLabel", "UnitLabel", "ReticuleLabel"}) {
            CHECK(menu.focus(name));
            CHECK(!value(menu, name).empty() && !value(menu, "DescriptionLabel").empty());
            menu.press(MenuKey::Down, 10);
        }
        menu.press(MenuKey::Down, 10);
        menu.press(MenuKey::Down, 10);
        CHECK(menu.focus("UnitLabel"));
        const auto initial = value(menu, "UnitOption");
        CHECK(!initial.empty());
        for (int j = 1; j <= kMeLanguages; ++j) {
            menu.press(MenuKey::Right, 12);
            CHECK(!value(menu, "UnitOption").empty());
            CHECK((value(menu, "UnitOption") == initial) == (j == kMeLanguages));
        }
        menu.press(MenuKey::Circle);
        menu.title.menus().give_back();
        CHECK(!settings.page && !menu.title.menus().store("VitaOptions"));
    }
}

TEST(me_vita_ux_modal) {
    const char* data = std::getenv("ME_CAMPAIGN_DATA_ROOT");
    const char* menus = std::getenv("ME_MENUS_PACKAGES");
    if (!data || !menus) return amrtest::skip("ME_CAMPAIGN_DATA_ROOT or ME_MENUS_PACKAGES unset");
    RetailTitle menu(data, menus, 0);
    if (!enter_options(menu)) return;
    const auto path = me_profile_path(menu.dir.path);
    const auto file = menu.dir.path + "/settings.sav";
    std::string error;
    menu.profile.chosen_language = "INT";
    CHECK(save_me_vita_options(menu.dir.path, menu.profile, error));
    const auto profile = file_contents(path), settings = file_contents(file);
    CHECK(profile.size() == 144 && !settings.empty());
    menu.press(MenuKey::Cross);
    menu.press(MenuKey::Down);
    menu.press(MenuKey::Right);
    CHECK(value(menu, "SubtitlesOptionButton") == "ON");
    me_save_step = [](const char* stage) { return std::string_view(stage) != "rename-primary"; };
    menu.press(MenuKey::Cross);
    me_save_step = nullptr;
    CHECK(menu.panel.page && !menu.profile.grip_rear_touch);
    CHECK(value(menu, "DescriptionLabel") == "Save failed");
    CHECK(file_contents(path) == profile && file_contents(file) == settings);
    menu.press(MenuKey::Cross);
    CHECK(!menu.panel.page && menu.profile.grip_rear_touch);
    CHECK(file_contents(path) == profile && file_contents(file) != settings);
    for (const auto& corrupt : {file, file + ".bak"}) std::ofstream(corrupt, std::ios::binary) << "bad";
    CHECK(boot_me_saves(menu.dir.path, menu.profile, error) == MeFileState::Good);
    CHECK(me_save_read_blocked(menu.dir.path));
    // A read failure after entering the native menus must still be reported on the page.
    CHECK(!me_use_retail_title(false, false, false, me_save_read_blocked(menu.dir.path), true));
    menu.profile.language = MeHudLanguage::INT;
    menu.press(MenuKey::Cross);
    CHECK(value(menu, "DescriptionLabel") == "Save read error");
    menu.press(MenuKey::Right);
    menu.press(MenuKey::Cross);
    CHECK(menu.panel.page && menu.profile.perf_mode == MePerfMode::Quality30);
    CHECK(value(menu, "DescriptionLabel") == "Save read error");
    CHECK(file_contents(path) == profile && file_contents(file) == "bad" && file_contents(file + ".bak") == "bad");
    menu.press(MenuKey::Circle);
    CHECK(!menu.panel.page);
}

TEST(me_native_vita_reset_damaged_settings) {
    const char* data = std::getenv("ME_CAMPAIGN_DATA_ROOT");
    const char* menus = std::getenv("ME_MENUS_PACKAGES");
    if (!data || !menus) return amrtest::skip("ME_CAMPAIGN_DATA_ROOT or ME_MENUS_PACKAGES unset");
    RetailTitle menu(data, menus, 0);
    const auto& dir = menu.dir.path;
    std::string error;
    CHECK(save_me_vita_options(dir, menu.profile, error));
    const auto profile = file_contents(me_profile_path(dir));
    const auto file = dir + "/settings.sav";
    std::ofstream(file, std::ios::binary) << "bad primary";
    std::ofstream(file + ".bak", std::ios::binary) << "bad backup";
    CHECK(boot_me_saves(dir, menu.profile, error) == MeFileState::Good);
    CHECK(me_save_status(dir).can_profile() && !me_save_status(dir).can_settings());
    const auto native_title = [&] { return me_use_retail_title(false, false, false, me_save_read_blocked(dir), true); };
    CHECK(!native_title());

    // Select Reset settings on the built-in title. This runs reset_me_damaged and reloads the saves.
    menu.profile.language = MeHudLanguage::INT;
    ConfigDb db;
    MeHud hud(db, menu.profile.language);
    hud.bind_profile(&menu.profile, dir);
    hud.saved_title(true, {});
    const auto& items = hud.state().items;
    CHECK(items.size() >= 3 && items[0] == "Try again" && items[1] == "Play without saving" &&
          items[2] == "Reset settings");
    hud.press(MeHudKey::Down);
    hud.press(MeHudKey::Down);
    hud.press(MeHudKey::Cross);
    CHECK(native_title() && file_contents(me_profile_path(dir)) == profile);
    CHECK(file_contents(file + ".damaged") == "bad primary");
    CHECK(file_contents(file + ".bak.damaged") == "bad backup");

    if (!enter_options(menu)) return;
    menu.press(MenuKey::Cross);
    CHECK(menu.panel.page && !menu.profile.grip_rear_touch);
    menu.press(MenuKey::Down);
    menu.press(MenuKey::Right);
    menu.press(MenuKey::Cross);
    CHECK(!menu.panel.page && menu.profile.grip_rear_touch);
    MeProfile saved;
    CHECK(boot_me_saves(dir, saved, error) == MeFileState::Good);
    CHECK(saved.grip_rear_touch && !me_save_read_blocked(dir));
}

TEST(me_native_vita_square_ignores_defaults) {
    const char* data = std::getenv("ME_CAMPAIGN_DATA_ROOT");
    const char* menus = std::getenv("ME_MENUS_PACKAGES");
    if (!data || !menus) return amrtest::skip("ME_CAMPAIGN_DATA_ROOT or ME_MENUS_PACKAGES unset");
    RetailTitle menu(data, menus, 0);
    if (!enter_options(menu)) return;
    std::string error;
    menu.profile.chosen_language = "INT";
    CHECK(save_me_vita_options(menu.dir.path, menu.profile, error));
    const auto path = me_profile_path(menu.dir.path), file = menu.dir.path + "/settings.sav";
    const auto profile = file_contents(path), settings = file_contents(file);
    CHECK(profile.size() == 144 && !settings.empty());
    menu.press(MenuKey::Cross);
    auto* page = menu.panel.page;
    CHECK(page && menu.scene() == page);
    for (auto key : {MenuKey::Right, MenuKey::Down, MenuKey::Right, MenuKey::Down,
                     MenuKey::Right, MenuKey::Down, MenuKey::Right}) menu.press(key, 12);
    const auto draft = [&] {
        return std::vector<std::string>{value(menu, "DifficultyOptionButton"), value(menu, "SubtitlesOptionButton"),
                                        value(menu, "UnitOption"), value(menu, "ReticuleOptionButton")};
    };
    const auto before = draft();
    CHECK(before[1] == "ON" && before[3] == "OFF");
    menu.press(MenuKey::Square);
    CHECK(menu.panel.page == page && menu.scene() == page && menu.focus("ReticuleLabel"));
    CHECK(draft() == before);
    CHECK(menu.profile.perf_mode == MePerfMode::Quality30 && !menu.profile.grip_rear_touch &&
          menu.profile.language == MeHudLanguage::INT && menu.profile.check_updates);
    CHECK(file_contents(path) == profile && file_contents(file) == settings);
    menu.press(MenuKey::Circle);
}

TEST(me_vita_ux_scene_and_film) {
    const char* data = std::getenv("ME_CAMPAIGN_DATA_ROOT");
    const char* menus = std::getenv("ME_MENUS_PACKAGES");
    if (!data || !menus) return amrtest::skip("ME_CAMPAIGN_DATA_ROOT or ME_MENUS_PACKAGES unset");
    RetailTitle menu(data, menus, 0);
    menu.main_menu();
    std::string why;
    CHECK(menu.title.menus().open("TdUI_InGame.TdSPPause", why));
    menu.press(0);
    menu.press(MenuKey::Down);
    menu.press(MenuKey::Cross);
    CHECK(apt::is_a(menu.scene(), "TdUIScene_PauseOptions") && menu.title.menus().blocks_gameplay_input());
    menu.press(MenuKey::Up);
    CHECK(menu.focus("VitaSettingsButton"));
    menu.press(MenuKey::Cross);
    CHECK(menu.panel.page && menu.panel.language_locked && menu.title.menus().blocks_gameplay_input());
    if (!menu.panel.page) return;
    CHECK(value(menu, "UnitOption") == "Title menu only");
    auto* language = ui::find_child(menu.ui, menu.scene(), names().make("UnitOption"), true);
    CHECK(language && !ui::enabled(menu.ui, language, 0, true));
    auto* label = ui::find_child(menu.ui, menu.scene(), names().make("UnitLabel"), true);
    CHECK(label && !ui::enabled(menu.ui, label, 0, false));
    menu.press(MenuKey::Down);
    menu.press(MenuKey::Down);
    CHECK(menu.focus("ReticuleLabel"));
    menu.press(MenuKey::Right);
    menu.press(MenuKey::Cross);
    CHECK(menu.profile.language == MeHudLanguage::INT && menu.profile.chosen_language.empty());
    CHECK(!menu.profile.check_updates && !menu.panel.page && menu.focus("VitaSettingsButton"));
}

TEST(me_vita_ux_capture_releases_held_key) {
    const char* data = std::getenv("ME_CAMPAIGN_DATA_ROOT");
    const char* menus = std::getenv("ME_MENUS_PACKAGES");
    if (!data || !menus) return amrtest::skip("ME_CAMPAIGN_DATA_ROOT or ME_MENUS_PACKAGES unset");
    RetailTitle menu(data, menus, 0);
    if (!enter_options(menu)) return;
    auto& client = menu.title.menus();
    menu.press(MenuKey::Select);
    CHECK(!menu.panel.page && menu.focus("VitaSettingsButton"));
    for (int i = 0; i < 10; ++i) menu.title.frame({MenuKey::Cross});
    CHECK(!menu.panel.page && (client.taken() & MenuKey::Cross));
    menu.press(0);
    CHECK(menu.panel.page && !client.taken());
    menu.press(MenuKey::Circle);
    CHECK(!menu.panel.page && !client.taken() && menu.focus("VitaSettingsButton"));
}

TEST(me_native_vita_recovery) {
    const char* data = std::getenv("ME_CAMPAIGN_DATA_ROOT");
    const char* menus = std::getenv("ME_MENUS_PACKAGES");
    if (!data || !menus) return amrtest::skip("ME_CAMPAIGN_DATA_ROOT or ME_MENUS_PACKAGES unset");
    RetailTitle menu(data, menus, 0);
    std::string error;
    menu.profile.chosen_language = "INT";
    CHECK(save_me_vita_options(menu.dir.path, menu.profile, error));
    const auto file = menu.dir.path + "/settings.sav";
    std::filesystem::copy_file(file, file + ".bak", std::filesystem::copy_options::overwrite_existing);
    std::ofstream(file, std::ios::binary) << "bad";
    CHECK(boot_me_saves(menu.dir.path, menu.profile, error) == MeFileState::Good);
    CHECK(me_save_status(menu.dir.path).recovered && file_contents(file + ".damaged") == "bad");
    menu.panel.bind(&menu.profile, menu.dir.path, {});
    CHECK(!menu.panel.notice.empty() && !menu.panel.show_notice);
    menu.main_menu();
    CHECK(menu.panel.show_notice);
    menu.press(0, 300);
    CHECK(!menu.panel.show_notice);
    for (auto k : {MenuKey::Left, MenuKey::Left, MenuKey::Up, MenuKey::Cross}) menu.press(k);
    CHECK(menu.panel.page && !value(menu, "UnitOption").empty());
    menu.press(MenuKey::Circle);
    CHECK(!menu.panel.show_notice && !menu.panel.page);
}

TEST(me_native_vita_cycles) {
    const char* data = std::getenv("ME_CAMPAIGN_DATA_ROOT");
    const char* menus = std::getenv("ME_MENUS_PACKAGES");
    if (!data || !menus) return amrtest::skip("ME_CAMPAIGN_DATA_ROOT or ME_MENUS_PACKAGES unset");
    RetailTitle menu(data, menus, 0);
    if (!enter_options(menu)) return;
    auto& client = menu.title.menus();
    const auto close = [&] {
        menu.press(MenuKey::Circle, 40);
        client.give_back();
        CHECK(!menu.panel.page && !client.store("VitaOptions"));
        CHECK(menu.ui.impl().closed.empty());
    };
    for (int i = 0; i < 10; ++i) {
        CHECK(menu.focus("VitaSettingsButton"));
        menu.press(MenuKey::Cross, 40);
        CHECK(menu.panel.page && value(menu, "TitleLabel") == "PS VITA");
        CHECK(value(menu, "DifficultyOptionButton") == "30 FPS");
        const auto created = [&] {
            size_t count = 0;
            menu.ui.vm.visit_created([&](const Object&) { ++count; });
            return count;
        };
        const auto objects = created();
        const auto reads = package_disk_reads();
        menu.press(0, 120);
        CHECK_EQ(created(), objects);
        CHECK_EQ(package_disk_reads(), reads);
        menu.press(MenuKey::Right, 12);
        CHECK(value(menu, "DifficultyOptionButton") == "60 FPS (Unlocked)");
        close();
        menu.press(MenuKey::Down, 12);
        menu.press(MenuKey::Down, 12);
        CHECK(menu.focus("VideoButton"));
        menu.press(MenuKey::Cross, 40);
        CHECK(apt::is_a(menu.scene(), "TdUIScene_VideoSettings"));
        CHECK(value(menu, "TitleLabel") != "PS VITA");
        close();
        menu.press(MenuKey::Up, 12);
        menu.press(MenuKey::Up, 12);
        menu.press(MenuKey::Up, 12);
        CHECK(menu.focus("GameSettingsButton"));
        menu.press(MenuKey::Cross, 40);
        CHECK(apt::is_a(menu.scene(), "TdUIScene_GameSettings"));
        CHECK(value(menu, "DifficultyLabel") == "DIFFICULTY LEVEL");
        CHECK(value(menu, "TitleLabel") == "GAME SETTINGS");
        close();
        menu.press(MenuKey::Up, 12);
        CHECK(menu.focus("ControlsButton"));
        menu.press(MenuKey::Cross, 40);
        CHECK(apt::is_a(menu.scene(), "TdUIScene_ControlsSettings"));
        CHECK(value(menu, "TitleLabel") == "CONTROLS");
        close();
        menu.press(MenuKey::Down, 12);
        menu.press(MenuKey::Down, 12);
        size_t retained = 0;
        menu.ui.vm.visit_created([&](const Object& o) {
            if (o.name == names().make("VitaOptions") || o.name == names().make("TdGameSettings")) ++retained;
        });
        std::printf("cycle %d retained=%u\n", i + 1, unsigned(retained));
        CHECK_EQ(retained, 0u);
    }
}
