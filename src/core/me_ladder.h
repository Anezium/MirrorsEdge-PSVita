#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

#include "actor_collision.h"

namespace amr {
class MeWorld;
class Vm;

struct MeLadderBrush {
    Object* volume;
    Object* component;
};
// Asks one brush whether a box from start to end meets it, and when.
using MeLadderTrace = std::function<bool(const MeLadderBrush&, const Vec3& start, const Vec3& end, const Vec3& extent, float& time)>;
// UTdMove_GrabTransfer 0x01208520: the place, the wall normal and the point to look at.
bool me_transfer_to_ladder(World& w, Object* pawn, Object* move, uint8_t hint, const std::vector<MeLadderBrush>& brushes,
                           const MeLadderTrace& trace, Vec3 (&out)[3]);

// Transfers sweep toward other ladders, independently of PawnUpdate.
class MeLadders {
public:
    void refresh(MeWorld& session);
    bool transfer(MeWorld& session, Object* pawn, Object* move, uint8_t hint, Vec3 (&out)[3]) const;

private:
    std::vector<MeLadderBrush> brushes_;
    uint64_t revision_ = uint64_t(-1);
    std::size_t levels_ = 0;
};

void me_tick_climb(World& w, Object* pawn, Object* move, float dt);
// Its two halves: UTdMove_Climb::TickMove (0x0120abe0), true on a fast way down, then the flight of that tick.
bool me_climb_flies(World& w, Object* pawn, Object* move, float dt);
void me_climb_flight(World& w, Object* pawn, Object* move, float dt);
void register_me_ladder_natives(Vm& vm);
}  // namespace amr
