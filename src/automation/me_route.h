#pragma once
#include "core/particle_source.h"
#include "automation/route.h"
#include "core/player.h"
#include "vita/me_sp01_vita.h"

namespace amr::vita {
inline route::View observe(Sp01VitaSession& game) {
    auto& w = game.story().scene.world;
    auto* pc = w.local_player()->controller();
    auto* pawn = w.get_object(pc, "Pawn");
    const bool live = pawn && w.is_live(pawn);
    const auto p = live ? w.get_vec(pawn,"Location") : Vec3{};
    return {p.x,p.y,p.z,w.get_rot(pc,"Rotation").yaw,live ? w.get_byte(pawn,"MovementState") : 0,
            !live || apt::property(pawn,"Health").as<int>(PropKind::Int) <= 0,game.story().active_checkpoint()};
}

inline PadSample controls(route::Pad p) {
    PadSample pad{};
    pad.dt = 1.f/30;
    pad.lx = p.lx;
    pad.ly = p.ly;
    pad.rx = p.rx;
    pad.ry = p.ry;
    switch (p.key) {
        case route::Key::Jump: pad.buttons = MeL1; break;
        case route::Key::Slide: pad.buttons = MeL2; break;
        case route::Key::Use: pad.buttons = MeCross; break;
        case route::Key::Attack: pad.buttons = MeSquare; break;
        case route::Key::None: break;
    }
    return pad;
}
} // namespace amr::vita
