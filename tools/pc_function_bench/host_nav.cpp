// The walking test of a policeman. The file is included, not linked, to reach its local functions.
#include "core/me_navigation.cpp"
#include "host.h"

using namespace amr;
using pcbench::Bench;

namespace {
Vec3 vector(Bench& b, const std::string& key) { return {b.number(key + "+0"), b.number(key + "+4"), b.number(key + "+8")}; }

// Gives the answer of the case and keeps what was asked.
struct AskedWorld final : CollisionWorld {
    Bench& b;
    CollisionStats none{};
    explicit AskedWorld(Bench& bench) : b(bench) {}
    void keep(const std::string& key, const Vec3& v) {
        b.number(key + "+0") = v.x;
        b.number(key + "+4") = v.y;
        b.number(key + "+8") = v.z;
    }
    bool sweep_cylinder(const Vec3&, const Vec3&, float, float, SweepHit*, const Vec3*, const LineTraceQuery*) override {
        throw std::runtime_error("a sweep in the place of a trace");
    }
    bool line_trace(const Vec3& start, const Vec3& end, const Vec3& extent, SweepHit* hit, const Object*, float, bool,
                    SweepContact, const LineTraceQuery* query) override {
        keep("trace.start", start);
        keep("trace.end", end);
        keep("trace.extent", extent);
        const auto* policy = query ? static_cast<const ActorLineTrace*>(query->context) : nullptr;
        b.loose("trace.flags") = policy ? policy->flags | 0x400 : 0;
        if (b.loose("hit") && hit) {
            hit->time = .5f;
            hit->location = vector(b, "contact");
        }
        return b.loose("hit");
    }
    const CollisionStats& stats() const override { return none; }
};

#ifndef BENCH_BEFORE_GUARD_MOVES
const pcbench::Register probe("probe_step", [](Bench& b) {
    auto world = std::make_shared<AskedWorld>(b);
    set_collision_world(world.get());
    return [&b, world] {
        Vec3 pos = vector(b, "start");
        const Vec3 way = vector(b, "way");
        SweepHit hit;
        probe_step(b.world, b.object("pawn"), pos, {way.x + pos.x, way.y + pos.y, pos.z + way.z}, vector(b, "size"), hit, 0, nullptr);
        for (int k = 0; k < 3; ++k) b.number("start+" + std::to_string(4 * k)) = (&pos.x)[k];
    };
});
#endif
}  // namespace
