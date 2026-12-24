// The way of the helicopter. The file is included to reach its local functions.
#include "core/me_helicopter_route.cpp"
#include "host.h"

using namespace amr;
using pcbench::Bench;

namespace {
const pcbench::Register way("helicopter_way", [](Bench& b) {
    return [&b] {
        auto *bot = b.object("bot"), *heli = b.object("self");
        b.loose("ret") = Air(b.world, bot, heli).aim_along(b.object("goal"));
    };
});
}  // namespace
