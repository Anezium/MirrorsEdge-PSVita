#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "actor_collision.h"

namespace amr {
class MeWorld;
class Vm;

// The PC volume owns PawnUpdate and the moves own the ladder references.
// Only the physical overlap must survive PawnUpdate clearing ActiveMovementVolume.
class MeLadders {
public:
    bool check(MeWorld& session, Object* pawn, const ActorShape& body, uint8_t state);
    bool transfer(MeWorld& session, Object* pawn, Object* move, uint8_t hint, Vec3 (&out)[3]) const;

private:
    void refresh(MeWorld& session);
    struct Brush {
        Object* volume;
        Object* component;
        ActorShape bounds;
    };
    std::vector<Brush> brushes_;
    uint64_t revision_ = uint64_t(-1);
    std::size_t levels_ = 0;
    Object* pawn_ = nullptr;
    Object* touching_ = nullptr;
};

void me_tick_climb(World& w, Object* pawn, Object* move, float dt);
void register_me_ladder_natives(Vm& vm);
}  // namespace amr
