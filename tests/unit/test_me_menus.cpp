#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <stdexcept>

#include "core/instance.h"
#include "core/ui/base.h"
#include "core/me_menus.h"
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
