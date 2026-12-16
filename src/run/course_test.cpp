#include "run.h"

namespace run {
namespace {

bool lap(const Terrain& t, Player& p) {
    int gate = 0;
    for (int i = 0; i < 30 * 120; ++i) {
        const Vec delta = route[p.gate + 1].feet - p.pos;
        const float error = std::remainder(std::atan2(delta.y, delta.x) - p.yaw, 4 * halfPi);
        Input in;
        in.turn = error / tick;
        in.forward = 1;
        if (p.gate == 0) in.jump = p.pos.y < -2540;
        if (p.gate == 1) in.jump = p.pos.y < -4630;
        if (p.gate == 2) in.jump = p.pos.x < 1170;
        if (p.gate == 3) in.jump = p.pos.x < -210;
        if (p.gate == 4) in.jump = p.pos.x < -2400;
        if (p.gate == 5) in.jump = p.pos.y > -6290;
        p.step(t, in);
        if (p.falls || i % 60 == 0 || gate != p.gate) {
            std::printf("%4d gate=%d xyz=%.0f,%.0f,%.0f vz=%.0f grounded=%d jumps=%d vaults=%d\n",
                        i, p.gate, p.pos.x, p.pos.y, p.pos.z, p.velocity.z,
                        p.grounded, p.jumps, p.vaults);
        }
        gate = p.gate;
        if (p.falls) return false;
        if (p.gate == finish) return p.jumps >= 4 && p.vaults >= 1;
    }
    return false;
}

}  // namespace

bool testCourse(const Terrain& t) {
    Player p;
    for (auto g : route)
        if (std::abs(t.floor(g.feet) - g.feet.z) > 2) return false;
    for (int i = 0; i < 300; ++i) p.step(t, Input{1});
    if (p.pos.y < hurdleHi.y || p.gate || p.jumps) return false;
    Input jump{1};
    jump.jump = true;
    for (int i = 0; i < 600 && !p.falls; ++i) p.step(t, i < 45 ? jump : Input{1});
    if (p.falls != 1 || p.gate != 1 || (p.pos - route[1].feet).length() > 1) return false;
    Input restart;
    restart.restart = true;
    p.step(t, restart);
    if (p.gate || p.falls || p.ticks || !lap(t, p)) return false;
    const int elapsed = p.ticks;
    p.step(t, Input{1});
    if (p.ticks != elapsed) return false;
    p.step(t, restart);
    if (!lap(t, p) || p.ticks != elapsed) return false;
    std::printf("PASS: block, fall, checkpoint, restart, two laps in %d ticks each\n", elapsed);
    return true;
}

}  // namespace run
