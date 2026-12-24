// The flight step of the helicopter. The file is included to reach its local functions.
#include "core/me_helicopter.cpp"
#include "host.h"

using namespace amr;
using pcbench::Bench;

namespace {
const pcbench::Register flight("helicopter_flight", [](Bench& b) {
    return [&b] {
        auto& w = b.world;
        auto* heli = b.object("self");
        auto step = flight_of(w, heli);
        step.advance(b.number("dt"), [&](Vec3 to) { return to; });
        w.set_vec(heli, "Location", step.location);
        store_flight(w, heli, step);
    };
});
}  // namespace
