#include "core/me_title.h"

#include <stdexcept>

#include "core/actor_collision.h"
#include "core/animtree.h"
#include "core/audio_runtime.h"
#include "core/config.h"
#include "core/game.h"
#include "core/kismet.h"
#include "core/matinee.h"
#include "core/me_parkour.h"
#include "core/me_training.h"
#include "core/natives_engine.h"
#include "core/player.h"
#include "core/ui/ui.h"

namespace amr {
namespace {
constexpr const char* kMap = "TdMainMenu";
}

MeTitle::MeTitle(const std::string& data, const std::vector<std::string>& folders, const std::string& language) {
    auto& lk = runtime_.linker;
    std::string why;
    runtime_.data_root = data;
    if (!load_pc_config(data + "/game", language, &runtime_.config, &why)) throw std::runtime_error(why);
    std::vector<std::string> names = {"Core", "Engine", "GameFramework", "IpDrv", "Ts", "Tp", "Fp", "TdGame"};
    for (auto& name : me_menu_packages(true)) names.push_back(std::move(name));
    names.push_back(kMap);
    for (const auto& name : names) {
        std::unique_ptr<Package> package;
        for (const auto& folder : folders)
            if ((package = Package::load_file(folder + "/" + name + ".upk", Package::Mode::kStream, &why))) break;
        if (!package || !package->summary().is_me()) throw std::runtime_error(name + ": expected v536/43 " + why);
        lk.add_package(std::move(package));
    }
    lk.link();
    if (!lk.errors().empty()) throw std::runtime_error(lk.errors().front());
    if (!instantiate_all(lk, &runtime_.instances, [&] {
            runtime_.applied = apply_config(lk, runtime_.config, runtime_.config);
        }) || !runtime_.instances.errors.empty())
        throw std::runtime_error(runtime_.instances.errors.empty() ? "title instances" : runtime_.instances.errors.front());
    runtime_.vm = std::make_unique<Vm>(lk);
    runtime_.vm->register_core_natives();
}

MeTitle::~MeTitle() {
    menus_.reset();
    player_.reset();
    if (collision_world() == &collision_) set_collision_world(nullptr);
    if (runtime_.vm && runtime_.vm->me_state == &state_) runtime_.vm->me_state = nullptr;
}

void MeTitle::start(MeProfile* profile, const std::string& save_dir) {
    auto& vm = *runtime_.vm;
    std::string error;
    world_ = std::make_unique<World>(runtime_.linker, vm);
    auto& w = *world_;
    w.set_game_config(runtime_.config);
    if (!w.adopt_levels({kMap}, &error)) throw std::runtime_error(error);
    collision_.cache_disabled = true;
    if (!collision_.add(runtime_.linker, kMap, &error)) throw std::runtime_error(error);
    actor_collision_reset();
    actor_collision_bind(runtime_.linker);
    set_collision_world(&collision_);
    register_kismet_natives(vm, w);
    w.register_natives();
    register_engine_actor_natives(vm, w);
    register_anim_natives(vm, w);
    register_audio_natives(vm, w);
    register_me_pc_startup_natives(vm);
    register_me_gameplay_natives(vm);
    register_me_player_natives(vm);
    register_me_parkour_natives(w, vm);
    vm.me_state = &state_;
    player_ = std::make_unique<LocalPlayer>(w, vm);
    menus_ = std::make_unique<MeMenus>(w, vm, *player_);
    if (!menus_->start(profile, save_dir, error)) throw std::runtime_error("menus: " + error);
    state_.scene_client = menus_->runtime().client;
    // The address that both scripts use to come back here.
    const auto game = start_game(w, vm, "?Name=Player?Game=TdGame.TdMenuGameInfo", player_.get());
    steps_ = game.steps;
    if (!game.error.empty()) throw std::runtime_error("title: " + game.error);
    // Behind the menus the director tracks of the map hold the camera (0x00e42290).
    w.kismet()->matinee()->directed_player = player_->controller();
    menus_->login();
}

MeMenuOrder MeTitle::frame(const MeMenuPad& pad) {
    menus_->keys(pad);
    if (!menus_->paused())
        world_->tick(pad.dt, [&](bool, float&) {
            player_->begin_frame();
            return true;
        });
    menus_->step(pad.dt);
    audio_tick(pad.dt, false);
    return menus_->take_order();
}

}  // namespace amr
