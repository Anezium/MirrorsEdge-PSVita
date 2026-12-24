// Which volumes stop a policeman. The file is included, not linked, to reach its local functions.
#include "core/actor_collision.cpp"
#include "host.h"

namespace {
const pcbench::Register volume("ai_volume", [](pcbench::Bench& b) {
    return [&b] {
        amr::CollisionClass cls{};
        cls.types[amr::TdAIPawnBlocking] = true;
        b.loose("ret") = !amr::td_volume_allows_trace(cls, nullptr, b.object("pawn"), 0);
    };
});
}  // namespace
