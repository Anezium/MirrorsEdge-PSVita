#pragma once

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
    void add(World& w, Object* volume);
    bool check(MeWorld& session, Object* pawn, const ActorShape& body, uint8_t state);
    bool transfer(MeWorld& session, Object* pawn, Object* move, uint8_t hint, Vec3 (&out)[3]) const;

private:
    struct Brush {
        Object* volume;
        Object* component;
        ActorShape bounds;
    };
    std::vector<Brush> brushes_;
    Object* pawn_ = nullptr;
    Object* touching_ = nullptr;
};

void me_tick_climb(World& w, Object* pawn, Object* move, float dt);
void register_me_ladder_natives(Vm& vm);
}  // namespace amr
