#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "actor_collision.h"

namespace amr {
class MeWorld;
class Vm;

// Transfers sweep toward other ladders, independently of PawnUpdate.
class MeLadders {
public:
    void refresh(MeWorld& session);
    bool transfer(MeWorld& session, Object* pawn, Object* move, uint8_t hint, Vec3 (&out)[3]) const;

private:
    struct Brush {
        Object* volume;
        Object* component;
    };
    std::vector<Brush> brushes_;
    uint64_t revision_ = uint64_t(-1);
    std::size_t levels_ = 0;
};

void me_tick_climb(World& w, Object* pawn, Object* move, float dt);
void register_me_ladder_natives(Vm& vm);
}  // namespace amr
