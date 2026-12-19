#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>

#include "core/actor_collision.h"
#include "core/me_runtime.h"
#include "core/me_world.h"
#include "core/particle_source.h"
#include "test.h"

using namespace amr;

namespace {

void check_training_grab(const char* data, const char* alc, int hz, int strafe_frames) {
    MeRuntime runtime;
    if (!runtime.boot(data, "INT", [](const auto&) {}, MeRuntime::Use::PrepareWorld))
        throw std::runtime_error("SP00 grab boot failed");
    MeWorld session(runtime);
    std::string why;
    if (!session.prepare(alc, why)) throw std::runtime_error(why);
    auto& w = session.world;
    auto& hud = session.enable_hud(MeHudLanguage::INT);
    const auto game = session.start();
    auto* pawn = game.pawn;
    if (!game.error.empty() || !pawn || !game.game) throw std::runtime_error("SP00 grab start failed");
    auto state = [&] { return w.get_byte(pawn, "MovementState"); };
    auto challenge = [&] { return w.get_byte(game.game, "ActiveMovementChallenge"); };
    int frame = 0;
    auto play = [&](int count, uint32_t buttons = 0, int ly = 128, int lx = 128) {
        PadSample pad{};
        pad.dt = 1.f / hz;
        pad.buttons = buttons;
        pad.ly = ly;
        pad.lx = lx;
        for (int i = 0; i < count; ++i) {
            hud.tick((frame + 1) * 1000 / hz - frame * 1000 / hz);
            ++frame;
            if (!session.tick_pad(pad)) throw std::runtime_error("lost SP00 grab tick");
        }
    };
    // Let the button tutorial release its input lock before changing the
    // active challenge. Use the script's start and the normal jump input.
    for (int i = 0; i < 30 * hz && hud.state().prompt.find("[L]") == std::string::npos; ++i) play(1);
    play(hz / 2);
    play(hz / 6, MeL1);
    play(2 * hz);
    play(hz / 2, MeL2);
    play(hz / 3);
    CHECK(session.press_hud(MeHudKey::Select) == MeHudAction::Objectives);
    CHECK(session.press_hud(MeHudKey::Select) == MeHudAction::Resume);
    play(hz / 2);
    CHECK(challenge() == 1);
    CHECK(w.event_parms(game.game, "StartMovementChallenge", [&](Function* fn, uint8_t* args) {
        auto* p = fn->find_prop(names().make("Index"));
        if (!p || p->pk != PropKind::Int) throw std::runtime_error("unexpected challenge ABI");
        const int32_t index = 15;
        std::memcpy(args + p->offset, &index, sizeof index);
    }));
    CHECK(w.event(game.game, "ReStartCurrentMovementChallenge"));
    play(5 * hz / 3);
    if (strafe_frames) {
        play(strafe_frames * hz / 30, 0, 128, 255);
        play(hz / 2);
    }
    play(hz, MeL1, 0);
    play(hz / 2);
    CHECK(challenge() == 15 && state() == 3);
    const std::string level = "Tutorial_p.TheWorld.PersistentLevel.";
    auto* cp = w.linker().find(level + "TdTutorialCheckpoint_19");
    CHECK(cp && w.get_object(game.game, "LastCheckPoint") == cp);
    const auto lip = w.get_vec(pawn, "MoveLedgeLocation");
    // The true handhold is on the parapet above the concealed roof.
    CHECK_NEAR(lip.z, 5024.f, .1f);
    auto* cable = w.linker().find(level + "TdZiplineVolume_0");
    if (!cable) throw std::runtime_error("missing SP00 cable");
    const auto spline = apt::property(cable, "SplineLocations");
    CHECK(spline.array().num > 1);
    CHECK(volume_contains_point(w, cable, spline.element(1).as<Vec3>(PropKind::Struct)));
    CHECK(!volume_contains_point(w, cable, lip));
    CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
}

}  // namespace

TEST(me_shimmy_sp00_grab_below_cable) {
    const char* data = std::getenv("ME_SP00_DATA");
    const char* alc = std::getenv("ME_SP00_ALC");
    if (!data || !alc) return;
    check_training_grab(data, alc, 30, 0);
    check_training_grab(data, alc, 60, 6);
}
